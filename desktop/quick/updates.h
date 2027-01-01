#pragma once

#include "app_update.h"
#include <windows.h>
#include <QPointer>
#include <QDateTime>
#include <QGuiApplication>
#include "hdrbridge_version.h"
#include <QAbstractNativeEventFilter>
#include <QDesktopServices>
#include <QSettings>
#include <QTimer>
#include <QWindow>
#include <QThreadPool>
#include <QUrl>
#include <aclapi.h>
#include <restartmanager.h>
#include <shellapi.h>

namespace quick {
using Handle=std::unique_ptr<void,decltype(&CloseHandle)>;
inline constexpr UINT WM_APP_UPDATE_PEER=WM_APP+25;
inline constexpr wchar_t peerMarker[]=L"HDRBridgeUpdateWindow";
namespace update=hdrbridge::app_update;

// Setup may run under a different administrator account after the UAC prompt.
inline bool allow_setup_access(HANDLE object, DWORD permissions) {
  alignas(DWORD) BYTE admins[SECURITY_MAX_SID_SIZE];
  DWORD size = sizeof(admins);
  if (!CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, admins, &size)) return false;

  PACL existing = nullptr;
  PSECURITY_DESCRIPTOR descriptor = nullptr;
  if (GetSecurityInfo(object, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr,
                      &existing, nullptr, &descriptor) != ERROR_SUCCESS) return false;
  std::unique_ptr<void, decltype(&LocalFree)> free_descriptor(descriptor, LocalFree);
  if (!existing) return true;  // A null DACL already allows access.

  EXPLICIT_ACCESSW entry{};
  entry.grfAccessPermissions = permissions;
  entry.grfAccessMode = GRANT_ACCESS;
  BuildTrusteeWithSidW(&entry.Trustee, admins);
  PACL updated = nullptr;
  if (SetEntriesInAclW(1, &entry, existing, &updated) != ERROR_SUCCESS) return false;
  std::unique_ptr<void, decltype(&LocalFree)> free_acl(updated, LocalFree);
  return SetSecurityInfo(object, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION,
                         nullptr, nullptr, updated, nullptr) == ERROR_SUCCESS;
}

// Restart Manager identifies blockers even when their window is on another desktop.
// Only cooperate with our own executable. Never terminate an arbitrary file owner.
inline bool close_update_peers(const std::filesystem::path& directory, std::stop_token stop) {
  const auto exe = directory / L"hdrbridge.exe";
  const auto cli = directory / L"bin" / L"hdrbridge.exe";
  DWORD session = 0;
  WCHAR key[CCH_RM_SESSION_KEY + 1]{};
  if (RmStartSession(&session, 0, key) != ERROR_SUCCESS) return false;
  struct SessionGuard {
    DWORD session;
    ~SessionGuard() { RmEndSession(session); }
  } guard{session};
  const WCHAR* files[] = {exe.c_str(), cli.c_str()};
  if (RmRegisterResources(session, 2, files, 0, nullptr, 0, nullptr) != ERROR_SUCCESS) return false;

  struct Peer { Handle process; HWND window; DWORD pid; };
  std::vector<Peer> peers;
  std::vector<RM_PROCESS_INFO> owners(8);
  const auto deadline = GetTickCount64() + 15000;
  auto request = [&](const Peer& peer, bool close) {
    if (stop.stop_requested()) return false;
    if (WaitForSingleObject(peer.process.get(), 0) == WAIT_OBJECT_0) return true;
    DWORD pid = 0;
    GetWindowThreadProcessId(peer.window, &pid);
    DWORD_PTR answer = 0;
    return pid == peer.pid && GetTickCount64() < deadline &&
        SendMessageTimeoutW(peer.window, WM_APP_UPDATE_PEER, close, pid,
                            SMTO_ABORTIFHUNG | SMTO_BLOCK, 1500, &answer) && answer == 1;
  };
  for (;;) {
    UINT needed = 0, count = static_cast<UINT>(owners.size());
    DWORD reason = 0;
    const DWORD result = RmGetList(session, &needed, &count, owners.data(), &reason);
    if (result == ERROR_MORE_DATA && needed > owners.size()) {
      owners.resize(needed);
      continue;
    }
    if (result != ERROR_SUCCESS || GetTickCount64() >= deadline) return false;
    for (UINT i = 0; i < count; ++i) {
      const auto& owner = owners[i].Process;
      const DWORD pid = owner.dwProcessId;
      if (pid == GetCurrentProcessId()) continue;
      Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid), CloseHandle);
      // Restart Manager can still list an exited peer on the second pass.
      if (!process && GetLastError() == ERROR_INVALID_PARAMETER) continue;
      if (!process) return false;
      if (WaitForSingleObject(process.get(), 0) == WAIT_OBJECT_0) continue;
      FILETIME created{}, exit{}, kernel{}, user{};
      if (!GetProcessTimes(process.get(), &created, &exit, &kernel, &user) ||
          CompareFileTime(&created, &owner.ProcessStartTime) != 0) return false;
      std::wstring path(32768, L'\0');
      DWORD len = static_cast<DWORD>(path.size());
      if (!QueryFullProcessImageNameW(process.get(), 0, path.data(), &len) ||
          _wcsicmp(path.c_str(), exe.c_str()) != 0) return false;
      HWND window = nullptr;
      DWORD window_pid = 0;
      while ((window = FindWindowExW(nullptr, window, nullptr, nullptr))) {
        GetWindowThreadProcessId(window, &window_pid);
        if (window_pid == pid && GetPropW(window, peerMarker)) break;
      }
      if (!window) return false;
      peers.push_back({std::move(process), window, pid});
    }
    if (peers.empty()) return true;
    for (const auto& peer : peers) if (!request(peer, false)) return false;
    for (const auto& peer : peers) if (!request(peer, true)) return false;
    for (const auto& peer : peers) {
      while (true) {
        if (stop.stop_requested() || GetTickCount64() >= deadline) return false;
        const auto status = WaitForSingleObject(peer.process.get(), 100);
        if (status == WAIT_OBJECT_0) break;
        if (status != WAIT_TIMEOUT) return false;
      }
    }
    peers.clear();
  }
}

class Updates final : public QObject, public QAbstractNativeEventFilter {
    Q_OBJECT
    Q_PROPERTY(bool locked READ locked NOTIFY changed)
    Q_PROPERTY(bool active READ active NOTIFY changed)
    Q_PROPERTY(bool ready READ ready NOTIFY changed)
    Q_PROPERTY(bool portable READ portable CONSTANT)
    Q_PROPERTY(QString version READ version NOTIFY changed)
    Q_PROPERTY(bool blocked MEMBER blocked)
    QTimer checkTimer, setupTimer;
    QSettings settings;
    QThreadPool executor;
    std::stop_source stopping;
    QPointer<QWindow> window;
    std::optional<update::Release> release;
    std::optional<update::VerifiedInstaller> installer;
    const std::filesystem::path directory=update::installation_directory();
    Handle process{nullptr,CloseHandle}, event{nullptr,CloseHandle};
    bool blocked=false,working=false,manualRequested=false;
    QString offered;
    void offer(bool manual) {
        if(!manual && (portable() || offered==version()))return;
        offered=version();
        if(!manual && blocked)emit available();
        else emit prompt();
    }

    qint64 lastOk()const{return settings.value("lastUpdateOk").toLongLong();}
    qint64 lastAttempt()const{return settings.value("lastUpdateAttempt").toLongLong();}
    void schedule(){
        auto delay=update::delay_until_automatic_check_ms(QDateTime::currentMSecsSinceEpoch(),lastOk(),lastAttempt());
        checkTimer.start(int(std::clamp<qint64>(delay,3000,3600000)));
    }
    bool nativeEventFilter(const QByteArray& type,void* msg,qintptr* result) override {
        if(type!="windows_generic_MSG"||!window)return false;
        auto m=static_cast<MSG*>(msg);
        if(m->message!=WM_APP_UPDATE_PEER||m->hwnd!=HWND(window->winId()))return false;
        const bool ok=m->lParam==GetCurrentProcessId()&&!blocked&&!working&&!process;
        if(ok&&m->wParam)QTimer::singleShot(0,this,[this]{if(window&&!blocked)window->close();});
        *result=ok?1:0;
        return true;
    }
    void install();
public:
    Updates(){
        executor.setMaxThreadCount(1);
        checkTimer.setSingleShot(true);
        connect(&checkTimer,&QTimer::timeout,this,[this]{check(false);});
        connect(&setupTimer,&QTimer::timeout,this,[this]{
            if(WaitForSingleObject(process.get(),0)==WAIT_OBJECT_0){
                setupTimer.stop(); event.reset();process.reset();emit changed();emit deferred();
            }else if(WaitForSingleObject(event.get(),0)==WAIT_OBJECT_0){
                setupTimer.stop();
                executor.start([this]{
                    const bool ok=close_update_peers(directory,stopping.get_token());
                    QMetaObject::invokeMethod(this,[this,ok]{
                        if(stopping.stop_requested())return;
                        if(ok && !blocked && window && WaitForSingleObject(process.get(),0)==WAIT_TIMEOUT &&
                           window->close())return;
                        ResetEvent(event.get());
                        setupTimer.start();
                    });
                });
            }
        });
    }
    void begin(QWindow* view,bool viewer=false){
        window=view;
        SetPropW(HWND(window->winId()),peerMarker,HANDLE(1));
        qApp->installNativeEventFilter(this);
        if(!viewer)startChecks();
    }
    void startChecks(){
        auto cached=update::parse_cached_release(settings.value("release").toString().toStdString());
        if(cached&&update::compare_versions(cached->version,HDRBRIDGE_VERSION_STRING).value_or(0)>0)
            release=cached;
        emit changed();
        schedule();
    }
    void shutdown(){
        stopping.request_stop();
        setupTimer.stop();
        checkTimer.stop();
    }
    ~Updates() override {
        shutdown();
        if(window)RemovePropW(HWND(window->winId()),peerMarker);
        if(qApp)qApp->removeNativeEventFilter(this);
        executor.waitForDone();
    }
    bool portable()const{return directory.empty();}
    bool active()const{return working;}
    bool locked()const{return process!=nullptr;}
    bool ready()const{return installer.has_value();}
    QString version()const{return release?QString::fromStdString(release->version):QString();}
    Q_INVOKABLE void check(bool manual=true){
        if(process||working){
            if(manual)manualRequested=true;
            return;
        }
        if(manual&&installer){emit prompt();return;}
        auto now=QDateTime::currentMSecsSinceEpoch();
        if(!update::should_check_updates(now,lastOk(),lastAttempt(),manual)){
            if(manual){
                if(release)offer(true);
                else if(lastOk()>=lastAttempt())emit notice("You have the latest version.");
                else emit notice("Update check failed");
            }
            schedule();
            return;
        }
        if(installer)return;
        checkTimer.stop();
        settings.setValue("lastUpdateAttempt",now);
        manualRequested=manual;
        working=true;emit changed();
        executor.start([this]{
            std::string error;
            auto result=update::check_latest(&error,stopping.get_token());
            QMetaObject::invokeMethod(this,[=,this]{
                if(stopping.stop_requested())return;
                working=false;
                if(result){
                    settings.setValue("lastUpdateOk",QDateTime::currentMSecsSinceEpoch());
                    settings.setValue("release",QString::fromStdString(update::serialize_release(*result)));
                    if(update::compare_versions(result->version,HDRBRIDGE_VERSION_STRING).value_or(0)>0)release=result;
                    else release.reset();
                }
                emit changed();
                if(manualRequested){
                    if(!result)emit notice(QString::fromStdString(error));
                    else if(release)offer(true);
                    else emit notice("You have the latest version.");
                } else if(result && release)offer(false);
                schedule();
            });
        });
    }
    Q_INVOKABLE void accept(){
        if(!release||working||process)return;
        if(portable()){
            QDesktopServices::openUrl(QUrl("https://github.com/RockLithium/hdrbridge/releases/latest"));return;
        }
        if(installer){install();return;}
        working=true;emit changed();
        executor.start([this,r=*release]{
            std::string error;
            auto result=update::download_installer(r,{},&error,stopping.get_token());
            QMetaObject::invokeMethod(this,[=,this]{
                if(stopping.stop_requested())return;
                working=false;installer=result;emit changed();
                if(!result)emit notice(QString::fromStdString(error));
                else install();
            });
        });
    }
signals:
    void prompt();
    void available();
    void deferred();
    void notice(QString message);
    void changed();
};
inline void Updates::install() {
  if (!installer || process || !window || portable()) return;
  if (blocked) { emit deferred(); return; }
  const auto& verified = *installer;
  std::string error;
  if (!hdrbridge::app_update::verify_installer(verified.path, verified.sha256, verified.size, &error)) {
    installer.reset();emit changed();
    emit notice(QString::fromStdString(error));
    return;
  }

  // Setup signals only after elevation and target validation. Cancelling UAC keeps this session.
  const auto pid = std::to_wstring(GetCurrentProcessId());
  const auto event_name = L"Local\\HDRBridgeUpdate-" + pid;
  const auto ready = CreateEventW(nullptr, TRUE, FALSE, event_name.c_str());
  const bool duplicate = GetLastError() == ERROR_ALREADY_EXISTS;
  event.reset(ready);
  const auto marker = directory / L"installed.dat";
  const bool current_user = GetPrivateProfileIntW(L"Install", L"CurrentUser", 0, marker.c_str()) != 0;
  const auto args = L"/SP- /SILENT /NORESTART /NOCLOSEAPPLICATIONS /UPDATEPID=" + pid +
                    L" /UPDATEPATH=\"" + directory.wstring() + L"\"" + (current_user ? L" /CURRENTUSER" : L"");
  SHELLEXECUTEINFOW info{};
  info.cbSize=sizeof(info);
  info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
  info.hwnd = HWND(window->winId());
  info.lpVerb = L"open";
  info.lpFile = verified.path.c_str();
  info.lpParameters = args.c_str();
  info.nShow = SW_SHOWNORMAL;
  const bool prepared = ready && !duplicate &&
      (current_user || (allow_setup_access(ready, EVENT_MODIFY_STATE | SYNCHRONIZE) &&
                        allow_setup_access(GetCurrentProcess(), SYNCHRONIZE)));
  const bool launched = prepared && ShellExecuteExW(&info);
  if (!launched || !info.hProcess) {
    const bool cancelled = prepared && !launched && GetLastError() == ERROR_CANCELLED;
    event.reset();
    if (cancelled) emit deferred();
    else emit notice("Could not launch the installer.");
    return;
  }
  process.reset(info.hProcess);
  emit changed();
  setupTimer.start(150);
}
} // namespace quick
