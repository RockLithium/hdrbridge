#pragma once

#include <QDir>
#include <QFileInfo>
#include <QStringList>
#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <wrl/implements.h>
#include <vector>

namespace quick {
enum class FileAction { Copy, Move };

struct TransferResult {
    QStringList failed;
    QStringList changed;
};

inline bool updateCutClipboard(DWORD initial,DWORD current,qsizetype attempted,qsizetype failed) {
    return initial && initial==current && failed<attempted;
}

// The batch HRESULT alone cannot distinguish a completed move from one
// skipped or cancelled halfway through. Give every source its own sink.
class TransferSink final : public Microsoft::WRL::RuntimeClass<
    Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IFileOperationProgressSink> {
public:
    bool completed=false;
    IFACEMETHODIMP PostCopyItem(DWORD,IShellItem*,IShellItem*,LPCWSTR,HRESULT hr,IShellItem* created) override {
        completed=SUCCEEDED(hr) && created;
        return S_OK;
    }
    IFACEMETHODIMP PostMoveItem(DWORD,IShellItem*,IShellItem*,LPCWSTR,HRESULT hr,IShellItem* created) override {
        completed=SUCCEEDED(hr) && created;
        return S_OK;
    }
    IFACEMETHODIMP StartOperations() override {return S_OK;}
    IFACEMETHODIMP FinishOperations(HRESULT) override {return S_OK;}
    IFACEMETHODIMP PreRenameItem(DWORD,IShellItem*,LPCWSTR) override {return S_OK;}
    IFACEMETHODIMP PostRenameItem(DWORD,IShellItem*,LPCWSTR,HRESULT,IShellItem*) override {return S_OK;}
    IFACEMETHODIMP PreMoveItem(DWORD,IShellItem*,IShellItem*,LPCWSTR) override {return S_OK;}
    IFACEMETHODIMP PreCopyItem(DWORD,IShellItem*,IShellItem*,LPCWSTR) override {return S_OK;}
    IFACEMETHODIMP PreDeleteItem(DWORD,IShellItem*) override {return S_OK;}
    IFACEMETHODIMP PostDeleteItem(DWORD,IShellItem*,HRESULT,IShellItem*) override {return S_OK;}
    IFACEMETHODIMP PreNewItem(DWORD,IShellItem*,LPCWSTR) override {return S_OK;}
    IFACEMETHODIMP PostNewItem(DWORD,IShellItem*,LPCWSTR,LPCWSTR,DWORD,HRESULT,IShellItem*) override {return S_OK;}
    IFACEMETHODIMP UpdateProgress(UINT,UINT) override {return S_OK;}
    IFACEMETHODIMP ResetTimer() override {return S_OK;}
    IFACEMETHODIMP PauseTimer() override {return S_OK;}
    IFACEMETHODIMP ResumeTimer() override {return S_OK;}
};

inline TransferResult transferFiles(const QStringList& files,const QString& folder,FileAction action) {
    using namespace Microsoft::WRL;
    TransferResult result;
    const auto init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE);
    if (FAILED(init)) return {files,{}};
    struct Apartment { ~Apartment(){ CoUninitialize(); } } apartment;
    auto item=[](const QString& path,ComPtr<IShellItem>& out){
        return SHCreateItemFromParsingName(QDir::toNativeSeparators(path).toStdWString().c_str(),
                                           nullptr,IID_PPV_ARGS(&out));
    };
    ComPtr<IShellItem> target;
    ComPtr<IFileOperation> op;
    if (FAILED(item(folder,target)) ||
        FAILED(CoCreateInstance(CLSID_FileOperation,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&op))) ||
        FAILED(op->SetOperationFlags(FOF_ALLOWUNDO|FOFX_ADDUNDORECORD|FOF_RENAMEONCOLLISION|FOF_NOERRORUI)))
        return {files,{}};
    const bool move=action==FileAction::Move;
    std::vector<ComPtr<TransferSink>> sinks;
    bool queued=false;
    for (const auto& path:files) {
        ComPtr<IShellItem> source;
        auto& sink=sinks.emplace_back(Make<TransferSink>());
        if (!sink) continue;
        // Moving into the same directory is a no-op, even with rename-on-collision.
        if (move && QDir(QFileInfo(path).absolutePath())==QDir(folder)) {
            sink->completed=true;
            continue;
        }
        if (FAILED(item(path,source))) continue;
        const auto hr=move ? op->MoveItem(source.Get(),target.Get(),nullptr,sink.Get())
                           : op->CopyItem(source.Get(),target.Get(),nullptr,sink.Get());
        queued |= SUCCEEDED(hr);
    }
    if (queued) op->PerformOperations();
    for (qsizetype i=0;i<files.size();++i) {
        if (!sinks[i] || !sinks[i]->completed) result.failed << files[i];
        else if (move) result.changed << QFileInfo(files[i]).absolutePath();
    }
    if (result.failed.size()!=files.size()) result.changed << folder;
    result.changed.removeDuplicates();
    return result;
}
} // namespace quick
