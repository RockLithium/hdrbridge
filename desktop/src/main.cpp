#include "hdrbridge_core.h"
#include "infrastructure/source_revision.h"
#include "hdr_preview_tiles.h"
#include "output_naming.h"
#include "hdrbridge_version.h"
#include "app_update.h"
#include "edit_panel.h"
#include "pixel_list.h"
#include "ui_language.h"
#include <map>

#include <Windows.h>
#include <windowsx.h>
#include <aclapi.h>
#include <restartmanager.h>
#include <commctrl.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dwmapi.h>
#include <dxgi1_6.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <uxtheme.h>
#include <vsstyle.h>
#include <vssym32.h>
#include <Richedit.h>
#include <wrl/client.h>

#include <atomic>
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <cwctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <iterator>
#include <limits>
#include <memory>
#include <mutex>
#include <nlohmann/json.hpp>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace ui = hdrbridge::desktop::i18n;

constexpr wchar_t kWindowClass[] = L"HDRBridgeMainWindow";
constexpr UINT WM_APP_PROGRESS = WM_APP + 1;
constexpr UINT WM_APP_SUCCESS = WM_APP + 2;
constexpr UINT WM_APP_ERROR = WM_APP + 3;
constexpr UINT WM_APP_OPEN_SOURCE = WM_APP + 4;
constexpr UINT WM_APP_SPLITTER_MOVE = WM_APP + 5;
constexpr UINT WM_APP_SPLITTER_END = WM_APP + 6;
constexpr UINT WM_APP_ITEM_STATUS = WM_APP + 7;
constexpr UINT WM_APP_SOURCE_INFO = WM_APP + 13;
constexpr UINT WM_APP_RESULT = WM_APP + 10;
constexpr UINT WM_APP_UPDATE_CHECK = WM_APP + 11;
constexpr UINT WM_APP_UPDATE_DOWNLOAD = WM_APP + 12;
constexpr UINT WM_APP_TASK_PROGRESS = WM_APP + 8;
constexpr UINT WM_APP_TASK_OUTPUT = WM_APP + 9;
constexpr UINT WM_APP_TASK_REORDER = WM_APP + 20;
constexpr UINT WM_APP_PREVIEW_READY = WM_APP + 21;
constexpr UINT WM_APP_PREVIEW_ERROR = WM_APP + 22;
constexpr UINT WM_APP_CENTER_COMBO = WM_APP + 24;
constexpr UINT WM_APP_UPDATE_PEER = WM_APP + 25;
constexpr UINT WM_APP_QUEUE_SELECT_ALL = WM_APP + 23;
constexpr UINT_PTR kProgressResetTimer = 1;
constexpr UINT_PTR kUpdateCheckTimer = 2;
constexpr UINT_PTR kActivityTimer = 3;
constexpr UINT_PTR kSetupTimer = 4;
constexpr wchar_t kLayoutRegistryPath[] = L"Software\\HDR Bridge\\Desktop";
constexpr UINT ID_CONTEXT_OPEN = 4001;
constexpr UINT ID_CONTEXT_FOLDER = 4002;
constexpr UINT ID_CONTEXT_REMOVE = 4003;
constexpr UINT ID_INTERPRET_IMAGE = 4099;
constexpr UINT ID_TASK_CLEAR_STATUS = 4010;
constexpr UINT ID_TASK_DELETE = 4011;
constexpr UINT ID_TASK_OPEN_SOURCE = 4012;
constexpr UINT ID_TASK_SOURCE_FOLDER = 4013;
constexpr UINT ID_TASK_OPEN_OUTPUT = 4014;
constexpr UINT ID_TASK_OUTPUT_FOLDER = 4015;
constexpr UINT ID_TASK_EDIT = 4016;
constexpr UINT ID_TASK_REMOVE_COMPLETED = 4017;
constexpr UINT ID_TASK_REMOVE_ALL = 4018;
constexpr UINT ID_TASK_START = 4019;
constexpr UINT IDC_PREVIEW_ZOOM = 5001;
constexpr UINT IDC_PREVIEW_FULLSCREEN = 5002;
constexpr UINT IDC_PREVIEW_COLLAPSE = 5003;
constexpr UINT IDC_PREVIEW_RESET = 5004;
constexpr UINT IDC_PREVIEW_SLIDER_NITS = 5005;
constexpr UINT IDC_PREVIEW_SLIDER_MULT = 5006;
constexpr UINT IDC_PREVIEW_SLIDER_BIAS = 5007;
constexpr UINT IDC_PREVIEW_SLIDER_COLOR = 5008;
constexpr UINT IDC_PREVIEW_PRESET_005 = 5009;
constexpr UINT IDC_PREVIEW_PRESET_020 = 5010;
constexpr UINT IDC_PREVIEW_PRESET_050 = 5011;
constexpr UINT IDC_PREVIEW_PRESET_080 = 5012;
constexpr UINT IDC_PREVIEW_PRESET_095 = 5013;
constexpr UINT IDC_PREVIEW_EYE_LIFT = 5014;
constexpr UINT IDC_PREVIEW_EYE_COLOR = 5015;

enum ControlId {
  IDC_OPEN = 100,
  IDC_SOURCE_PATH,
  IDC_INSPECTOR,
  IDC_FORMAT,
  IDC_LOSSLESS,
  IDC_COPY_EXIF,
  IDC_COPY_XMP,
  IDC_QUALITY,
  IDC_QUALITY_VALUE,
  IDC_CONVERT,
  IDC_CANCEL,
  IDC_PROGRESS = 113,
  IDC_STATUS,
  IDC_OUTPUT_PATH,
  IDC_LOG
  ,IDC_GAMUT
  ,IDC_TRANSFER
  ,IDC_REPRESENTATION
  ,IDC_GAINMAP_RESOLUTION
  ,IDC_GAINMAP_CHANNELS
  ,IDC_SOURCE_FOLDER
  ,IDC_CHOOSE_FOLDER
  ,IDC_FOLDER_PATH
  ,IDC_BASE_NAME
  ,IDC_NAME_SUFFIX
  ,IDC_COLLISION
  ,IDC_QUEUE
  ,IDC_REMOVE
  ,IDC_CLEAR
  ,IDC_QUEUE_LABEL
  ,IDC_OUTPUT_LABEL
  ,IDC_INSPECTOR_LABEL
  ,IDC_ACTIVITY_TOGGLE
  ,IDC_TITLE
  ,IDC_VERSION
  ,IDC_RESET_LAYOUT
  ,IDC_RESET_SETTINGS
  ,IDC_VERTICAL_SPLITTER
  ,IDC_HORIZONTAL_SPLITTER
  ,IDC_TASKS
  ,IDC_TASKS_LABEL
  ,IDC_USE_SUFFIX
  ,IDC_FILES_SPLITTER
  ,IDC_REMOVE_ALL_TASKS
  ,IDC_TIFF_COMPRESSION
  ,IDC_GAINMAP_EXPORT_FORMAT
  ,IDC_PREVIEW_TOGGLE
  ,IDC_LOOK_LABEL
  ,IDC_LUMA_SUMMARY
  ,IDC_LUMA_RESET
  ,IDC_PHOTO_FRAME
  ,IDC_RIGHT_SPLITTER
  ,IDC_DEPTH
  ,IDC_CHROMA
};

enum class QueueStatus { pending, running, success, skipped, failed };

struct TaskOptions {
  hdrbridge::ConversionOptions conversion;
  // Editor preferences survive suppression in the effective encoder options.
  bool raw_exif = true;
  bool raw_xmp = true;
  std::wstring mode;
  bool use_source_folder = true;
  std::filesystem::path selected_folder;
  std::wstring base_name;
  std::wstring suffix;
  bool use_suffix = true;
  hdrbridge::desktop::CollisionPolicy collision =
      hdrbridge::desktop::CollisionPolicy::auto_number;
};

struct ConversionTask {
  std::filesystem::path source;
  std::filesystem::path output;
  TaskOptions options;
  QueueStatus status = QueueStatus::pending;
  int progress = 0;
  std::wstring reason;
};

struct QueueItemStatus {
  QueueStatus status = QueueStatus::pending;
  std::wstring reason;
};

struct ItemStatusPayload {
  size_t index = 0;
  QueueStatus status = QueueStatus::pending;
  std::wstring label;
  std::wstring reason;
};

struct TaskProgressPayload {
  size_t index = 0;
  int item_progress = 0;
  int overall_progress = 0;
  std::wstring stage;
};

struct TaskOutputPayload {
  size_t index = 0;
  std::filesystem::path output;
};

struct PreviewPayload {
  uint64_t generation = 0;
  hdrbridge::PreviewImage image;
  std::vector<hdrbridge::preview::MipLevel> mip_levels;
};

struct PreviewErrorPayload {
  uint64_t generation = 0;
  std::wstring error;
};

std::wstring widen(const std::string& input);

struct PreviewRequest {
  uint64_t generation = 0;
  std::filesystem::path path;
  std::shared_ptr<std::atomic_bool> cancel;
  hdrbridge::DecodeOptions decode;
};

struct PreviewWorker {
  std::mutex mutex;
  std::condition_variable cv;
  bool stop = false;
  bool has_pending = false;
  PreviewRequest pending;
  std::shared_ptr<std::atomic_bool> active_cancel;
  std::thread thread;

  ~PreviewWorker() { shutdown(); }

  void submit(HWND window, uint64_t generation, std::filesystem::path path,
              std::shared_ptr<std::atomic_bool> cancel, hdrbridge::DecodeOptions decode) {
    {
      std::lock_guard<std::mutex> lock(mutex);
      if (stop) return;
      if (!thread.joinable()) {
        thread = std::thread([this, window] { run(window); });
      }
      if (active_cancel) active_cancel->store(true);
      if (has_pending && pending.cancel) pending.cancel->store(true);
      pending = {generation, std::move(path), std::move(cancel), decode};
      has_pending = true;
    }
    cv.notify_one();
  }

  void cancel_all() {
    std::lock_guard<std::mutex> lock(mutex);
    if (active_cancel) active_cancel->store(true);
    if (has_pending && pending.cancel) pending.cancel->store(true);
    has_pending = false;
    pending = {};
  }

  void shutdown() {
    {
      std::lock_guard<std::mutex> lock(mutex);
      stop = true;
      if (active_cancel) active_cancel->store(true);
      if (has_pending && pending.cancel) pending.cancel->store(true);
      has_pending = false;
      pending = {};
    }
    cv.notify_all();
    if (thread.joinable()) thread.join();
  }

  void run(HWND window) {
    for (;;) {
      PreviewRequest job;
      {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&] { return stop || has_pending; });
        if (stop && !has_pending) break;
        job = std::move(pending);
        pending = {};
        has_pending = false;
        active_cancel = job.cancel;
      }
      auto clear_active = [&] {
        std::lock_guard<std::mutex> lock(mutex);
        if (active_cancel == job.cancel) active_cancel.reset();
      };
      if (job.cancel && !job.cancel->load()) {
        try {
          auto image = hdrbridge::decode_preview(
              job.path, std::numeric_limits<uint32_t>::max(), {}, job.cancel.get(), job.decode);
          if (!job.cancel->load()) {
            std::vector<hdrbridge::preview::MipLevel> mip_levels;
            auto prepare = [&]<class T>(std::vector<T>& pixels) {
              try {
                mip_levels = hdrbridge::preview::build_2x_mip_levels(
                    image.width, image.height, pixels, 64u, job.cancel.get());
              } catch (const std::exception&) {
                mip_levels.clear();
              }
              hdrbridge::preview::premultiply_for_upload(pixels, job.cancel.get());
              for (auto& level : mip_levels)
                hdrbridge::preview::premultiply_for_upload(level.pixels<T>(), job.cancel.get());
            };
            if (image.linear_fp32) prepare(image.rgba_fp32);
            else prepare(image.rgba_fp16);
            if (!job.cancel->load()) {
              auto payload = std::make_unique<PreviewPayload>(
                  PreviewPayload{job.generation, std::move(image), std::move(mip_levels)});
              if (PostMessageW(window, WM_APP_PREVIEW_READY, 0,
                               reinterpret_cast<LPARAM>(payload.get()))) {
                payload.release();
              }
            }
          }
        } catch (const std::exception& error) {
          if (!job.cancel->load()) {
            PostMessageW(window, WM_APP_PREVIEW_ERROR, 0,
                         reinterpret_cast<LPARAM>(new PreviewErrorPayload{
                             job.generation, widen(error.what())}));
          }
        }
      }
      clear_active();
    }
  }
};

struct SuccessPayload {
  std::vector<hdrbridge::ConversionResult> results;
  size_t succeeded = 0;
  size_t skipped = 0;
  size_t failed = 0;
};

struct UpdateCheckPayload {
  std::optional<hdrbridge::app_update::Release> release;
  std::string error;
  bool manual = false;
  bool from_network = false;
};
struct UpdateDownloadPayload {
  std::optional<hdrbridge::app_update::VerifiedInstaller> path;
  std::string error;
};

using hdrbridge::desktop::PixelList;

struct SourceStamp {
  hdrbridge::detail::SourceRevision revision;
  uintmax_t size;
  std::filesystem::file_time_type modified;
  bool operator==(const SourceStamp&) const = default;
};

SourceStamp source_stamp(const std::filesystem::path& path) {
  std::error_code ec;
  const auto size = std::filesystem::file_size(path, ec);
  if (ec) return {};
  const auto modified = std::filesystem::last_write_time(path, ec);
  if (ec) return {};
  return {hdrbridge::detail::source_revision(path), size, modified};
}

struct InspectedSource {
  std::filesystem::path path;
  SourceStamp stamp;
  hdrbridge::SourceInfo info;
};

struct SourceColors {
  std::map<std::filesystem::path, std::pair<SourceStamp, hdrbridge::InputColor>> overrides;
  hdrbridge::WorkingFormat working = hdrbridge::WorkingFormat::pq16;

  hdrbridge::DecodeOptions get(const std::filesystem::path& path, const SourceStamp& stamp) {
    auto it = overrides.find(path);
    if (it != overrides.end() && stamp.revision.valid && stamp != it->second.first) {
      overrides.erase(it);
      it = overrides.end();
    }
    return {it != overrides.end() ? it->second.second : hdrbridge::InputColor{}, working};
  }
};

// IDs 7 and 8 belong to retired frame settings.
constexpr int kExr = 9, kHeif = 10;
constexpr int kFormatOrder[] = {0, 1, 5, kHeif, 3, 2, 4, kExr, 6};
constexpr const char* kExrSpaces[]{"rec2020","aces","acescg","p3","prophoto","srgb"};
constexpr const wchar_t* kExrLabels[]{
    HB_UI("Linear Rec.2020"), L"ACES", L"ACEScg", HB_UI("Linear Display P3"),
    HB_UI("Linear ProPhoto RGB"), HB_UI("Linear sRGB")};

int selected_format(HWND combo) {
  const auto row = SendMessageW(combo, CB_GETCURSEL, 0, 0);
  return row >= 0 && row < int(std::size(kFormatOrder)) ? kFormatOrder[row] : 0;
}
void select_format(HWND combo, int id) {
  auto row = std::find(std::begin(kFormatOrder), std::end(kFormatOrder), id);
  SendMessageW(combo, CB_SETCURSEL, row == std::end(kFormatOrder) ? 0 : row - kFormatOrder, 0);
}

struct FramePreferences {
  struct Layout { const wchar_t* name; int first, count; };
  static constexpr Layout layouts[]={{L"Outer",0,3},{L"Inset",0,3},{L"Bar",1,4},{L"Overlay",0,0}};
  static constexpr int count=int(std::size(layouts));
  int style=0, bg[count]={}, hidden[count]={};
  FramePreferences() { for(int i=0;i<count;++i) bg[i]=layouts[i].first; }
  int card(int i) const {
    if(i<0) return 0;
    int start=1, stride=1;
    for(int n=0;n<count;++n) {
      int length=std::max(1,layouts[n].count);
      if(n<i) start+=length;
      stride+=length;
    }
    return start+bg[i]-layouts[i].first+stride*hidden[i];
  }
  bool operator==(const FramePreferences&) const = default;
  void apply(hdrbridge::ConversionOptions& o) const {
    o.frame_style=style;
    o.frame_background=bg[style];
    o.frame_camera=!(hidden[style]&1);
    o.frame_parameters=!(hidden[style]&2);
  }
  void load_task(const hdrbridge::ConversionOptions& o) {
    style=o.frame_style;
    bg[style]=o.frame_background;
    hidden[style]=(!o.frame_camera)+2*(!o.frame_parameters);
  }
  void save() const {
    RegSetKeyValueW(HKEY_CURRENT_USER,kLayoutRegistryPath,L"FramePresets",REG_BINARY,this,sizeof(*this));
  }
  void read() {
    int stored[1+2*count]{};
    DWORD size=sizeof(stored);
    FramePreferences v;
    if(RegGetValueW(HKEY_CURRENT_USER,kLayoutRegistryPath,L"FramePresets",RRF_RT_REG_BINARY,nullptr,stored,&size)!=ERROR_SUCCESS ||
       size<3*sizeof(int) || (size-sizeof(int))%(2*sizeof(int))!=0) return;
    const int n=(int(size/sizeof(int))-1)/2;
    v.style=stored[0];
    if(v.style<0 || v.style>=n) return;
    for(int i=0;i<n;++i) {
      v.bg[i]=stored[1+i];
      v.hidden[i]=stored[1+n+i];
      if(v.hidden[i]<0 || v.hidden[i]>3 || v.bg[i]<layouts[i].first ||
         v.bg[i]>=layouts[i].first+std::max(1,layouts[i].count)) return;
    }
    *this=v;
  }
};
struct FrameText {
  SourceStamp stamp{};
  std::string camera, parameters;
};
struct AppState {
  FramePreferences frame_defaults,task_frame;
  FrameText task_text;
  std::map<std::filesystem::path,FrameText> captions;
  HWND frame_popup=nullptr;
  SourceColors colors;
  std::atomic<hdrbridge::WorkingFormat> task_format{hdrbridge::WorkingFormat::pq16};
  PixelList files_view, tasks_view;
  HWND window = nullptr;
  HWND open = nullptr;
  HWND source_path = nullptr;
  HWND inspector = nullptr;
  HWND format = nullptr;
  HWND lossless = nullptr;
  HWND copy_exif = nullptr;
  HWND copy_xmp = nullptr;
  HWND quality = nullptr;
  HWND quality_value = nullptr;
  HWND convert = nullptr;
  HWND cancel_button = nullptr;
  HWND remove_all_tasks = nullptr;
  HWND progress = nullptr;
  HWND status = nullptr;
  HWND output_path = nullptr;
  HWND log = nullptr;
  std::wstring activity_text = HB_UI("Ready. Detailed conversion activity appears here.");
  std::wstring inspector_text = HB_UI("No file selected");
  std::wstring base_name_cue = HB_UI("Base name");
  HWND gamut = nullptr;
  HWND transfer = nullptr;
  HWND representation = nullptr;
  HWND gainmap_resolution = nullptr;
  HWND gainmap_channels = nullptr;
  HWND depth = nullptr, chroma = nullptr;
  HWND tiff_compression = nullptr;
  HWND gainmap_export_format = nullptr;
  HWND source_folder = nullptr;
  HWND choose_folder = nullptr;
  HWND folder_path = nullptr;
  HWND base_name = nullptr;
  HWND name_suffix = nullptr;
  HWND collision = nullptr;
  HWND queue = nullptr;
  HWND remove = nullptr;
  HWND clear = nullptr;
  HWND queue_label = nullptr;
  HWND output_label = nullptr;
  HWND inspector_label = nullptr;
  HWND activity_toggle = nullptr;
  int activity_angle = 90;
  HWND title = nullptr;
  HWND version = nullptr;
  const std::filesystem::path install_dir = hdrbridge::app_update::installation_directory();
  using Handle = std::unique_ptr<void, decltype(&CloseHandle)>;
  Handle setup_process{nullptr, CloseHandle};
  Handle setup_ready{nullptr, CloseHandle};
  bool update_busy = false;
  bool update_manual_requested = false;
  bool update_prompt_open = false;
  std::optional<hdrbridge::app_update::VerifiedInstaller> ready_installer;
  std::optional<hdrbridge::app_update::Release> pending_release;
  std::string offered_update_version;
  HWND reset_layout = nullptr;
  HWND reset_settings = nullptr;
  HWND preview_toggle = nullptr;
  std::unique_ptr<hdrbridge::desktop::EditWorkbench> edit_workbench;
  bool left_collapsed = false;
  bool right_collapsed = false;
  bool preview_fullscreen = false;
  WINDOWPLACEMENT fs_saved_placement{sizeof(WINDOWPLACEMENT)};
  LONG_PTR fs_saved_style = 0;
  HWND right_splitter = nullptr;
  HWND look_label = nullptr;
  HWND luma_summary = nullptr;
  HWND luma_reset = nullptr;
  HWND photo_frame_check = nullptr;
  std::string luma_mode = "identity";  // "identity" | "nits" | "mult"
  double luma_target_nits = 1000.0;
  double luma_multiplier = 1.0;
  double luma_midtone_follow = 0.50;
  double luma_color_boost = 0.0;
  bool photo_frame_enabled = false;
  // Backup while editing a single queued task
  std::string backup_luma_mode = "identity";
  double backup_luma_target_nits = 1000.0;
  double backup_luma_multiplier = 1.0;
  double backup_luma_midtone_follow = 0.50;
  double backup_luma_color_boost = 0.0;
  bool backup_photo_frame_enabled = false;
  HWND vertical_splitter = nullptr;
  HWND horizontal_splitter = nullptr;
  HWND tasks = nullptr;
  HWND tasks_label = nullptr;
  HWND use_suffix = nullptr;
  HWND files_splitter = nullptr;
  HFONT font = nullptr;
  HFONT cjk_font = nullptr;
  HFONT small_font = nullptr;
  HFONT small_cjk_font = nullptr;
  HFONT title_font = nullptr;
  HFONT version_font = nullptr;
  HBRUSH background_brush = nullptr;
  HBRUSH surface_brush = nullptr;
  COLORREF background_color = RGB(244, 246, 248);
  COLORREF surface_color = RGB(255, 255, 255);
  COLORREF text_color = RGB(28, 35, 43);
  COLORREF muted_text_color = RGB(92, 104, 116);
  std::filesystem::path input;
  std::filesystem::path output;
  // Inspecting a source must preserve the user's custom output folder.
  bool use_source_folder = true;
  std::filesystem::path selected_folder;
  std::vector<std::filesystem::path> inputs;
  std::vector<std::optional<InspectedSource>> input_infos;
  std::vector<QueueItemStatus> input_statuses;
  std::vector<ConversionTask> conversion_tasks;
  int editing_task = -1;
  int drag_task = -1;
  std::atomic_bool cancel{false};
  bool running = false;
  HWND settings_window = nullptr;
  bool install_after_settings = false;
  HWND update_owner() const { return settings_window ? settings_window : window; }
  HWND working_format_control = nullptr, reset_settings_control = nullptr;
  DWORD appearance = 0;
  DWORD scope_resolution = 0;
  DWORD base_settings = 0;
  bool dark = false;
  int right_panel_width = 620;
  int tri_left_width = 500;
  int tri_right_width = 500;
  bool activity_collapsed = false;
  bool prefer_left = false;
  bool narrow_preview = false;
  int activity_panel_height = 210;
  int files_panel_height = 270;
  int active_format = 0;
  int last_encoding_format = -1;
  bool use_suffix_enabled = true;
  bool updating_suffix_ui = false;
  struct DesktopFormatOptions {
    int quality = 95;
    int frame_png_compression = 4;
    int frame_avif_quality = 95;
    int transfer = 0;
    struct Encoding {
      int depth = 10;
      std::string chroma = "444";
    };
    Encoding direct, gainmap;
    Encoding& encoding() { return transfer == 2 ? gainmap : direct; }
    const Encoding& encoding() const { return transfer == 2 ? gainmap : direct; }
    int scale_index = 2;
    int channels = 1;
    int extraction = 0;
    bool lossless = true;
    bool compressed = true;
    bool exif = true;
    bool xmp = true;
    std::string direct_gamut = "rec2020";
    std::string gainmap_gamut = "p3";
    std::string frame_format = "jpeg";
    std::wstring suffix;
  };
  std::array<DesktopFormatOptions, kHeif+1> format_options{};
  bool has_main_backup = false;
  int backup_active_format = 0;
  bool backup_use_suffix = true;
  bool backup_use_source_folder = true;
  std::filesystem::path backup_selected_folder;
  int backup_collision = 0;
  std::array<DesktopFormatOptions, kHeif+1> backup_format_options{};
  PreviewWorker preview_worker;
  std::shared_ptr<std::atomic_bool> preview_cancel;
  uint64_t preview_generation = 0;
  bool preview_enabled = false;
  std::filesystem::path preview_source;
};

bool font_available(const wchar_t* family) {
  LOGFONTW query{};
  query.lfCharSet = DEFAULT_CHARSET;
  wcsncpy_s(query.lfFaceName, family, _TRUNCATE);
  bool found = false;
  HDC dc = GetDC(nullptr);
  EnumFontFamiliesExW(dc, &query,
      [](const LOGFONTW*, const TEXTMETRICW*, DWORD, LPARAM parameter) -> int {
        *reinterpret_cast<bool*>(parameter) = true;
        return 0;
      }, reinterpret_cast<LPARAM>(&found), 0);
  ReleaseDC(nullptr, dc);
  return found;
}

struct EmbeddedUiFonts {
  static HANDLE load(const wchar_t* name) {
    HMODULE module = GetModuleHandleW(nullptr);
    HRSRC resource = FindResourceW(module, name, RT_RCDATA);
    if (!resource) return nullptr;
    void* data = LockResource(LoadResource(module, resource));
    DWORD count = 0;
    return data ? AddFontMemResourceEx(data, SizeofResource(module, resource), nullptr, &count)
                : nullptr;
  }

  HANDLE regular = load(L"UBUNTU_REGULAR");
  HANDLE bold = load(L"UBUNTU_BOLD");

  ~EmbeddedUiFonts() {
    if (bold) RemoveFontMemResourceEx(bold);
    if (regular) RemoveFontMemResourceEx(regular);
  }
};

const wchar_t* ui_english_font_family() {
  // Memory fonts are private to this process and cannot be enumerated.
  static const EmbeddedUiFonts fonts;
  static const bool ubuntu = fonts.regular || font_available(L"Ubuntu");
  return ubuntu ? L"Ubuntu" : L"Segoe UI";
}

const wchar_t* ui_cjk_font_family() {
  static const wchar_t* japanese = []() -> const wchar_t* {
    for (const auto* face : {L"Yu Gothic UI", L"Meiryo UI", L"Yu Gothic", L"MS UI Gothic", L"MS Gothic"})
      if (font_available(face)) return face;
    return nullptr;
  }();
  if (ui::current_language().script == ui::LabelScript::japanese && japanese) return japanese;
  static const wchar_t* family = font_available(L"Microsoft YaHei UI")
      ? L"Microsoft YaHei UI"
      : (font_available(L"Microsoft YaHei") ? L"Microsoft YaHei" : (japanese ? japanese : L"Segoe UI"));
  return family;
}

struct FontRun {
  std::wstring_view text;
  bool use_cjk = false;
};

std::vector<FontRun> split_font_runs(HDC dc, HFONT primary_font, std::wstring_view text) {
  std::vector<FontRun> runs;
  if (text.empty()) return runs;
  const HGDIOBJ old_font = primary_font ? SelectObject(dc, primary_font) : nullptr;
  std::vector<WORD> glyphs(text.size(), 0);
  const DWORD res = GetGlyphIndicesW(dc, text.data(), static_cast<int>(text.size()),
                                     glyphs.data(), GGI_MARK_NONEXISTING_GLYPHS);
  if (old_font) SelectObject(dc, old_font);
  if (res == GDI_ERROR) {
    runs.push_back({text, false});
    return runs;
  }
  size_t index = 0;
  while (index < text.size()) {
    const wchar_t ch = text[index];
    const bool use_cjk = ch >= 0x80 && glyphs[index] == 0xFFFF;
    size_t next = index + 1;
    while (next < text.size()) {
      const wchar_t nch = text[next];
      const bool n_cjk = nch >= 0x80 && glyphs[next] == 0xFFFF;
      if (n_cjk != use_cjk) break;
      ++next;
    }
    runs.push_back({text.substr(index, next - index), use_cjk});
    index = next;
  }
  return runs;
}

int measure_mixed_width(HDC dc, HFONT primary_font, HFONT cjk_font, std::wstring_view text) {
  if (text.empty()) return 0;
  const auto runs = split_font_runs(dc, primary_font, text);
  const HGDIOBJ saved = SelectObject(dc, primary_font);
  int total = 0;
  for (const auto& run : runs) {
    SelectObject(dc, (run.use_cjk && cjk_font) ? cjk_font : primary_font);
    SIZE sz{};
    GetTextExtentPoint32W(dc, run.text.data(), static_cast<int>(run.text.size()), &sz);
    total += sz.cx;
  }
  SelectObject(dc, saved);
  return total;
}

std::wstring fit_mixed_text(HDC dc, HFONT primary_font, HFONT cjk_font,
                            std::wstring_view text, int max_width, UINT flags) {
  if (max_width <= 0 || text.empty()) return std::wstring(text);
  if (measure_mixed_width(dc, primary_font, cjk_font, text) <= max_width) {
    return std::wstring(text);
  }
  if ((flags & DT_PATH_ELLIPSIS) != 0) {
    const size_t slash = text.find_last_of(L"\\/");
    if (slash != std::wstring_view::npos) {
      const std::wstring_view file = text.substr(slash);
      const std::wstring_view dir = text.substr(0, slash);
      std::wstring root;
      const size_t first_sep = dir.find_first_of(L"\\/");
      if (first_sep != std::wstring_view::npos) {
        root = std::wstring(dir.substr(0, first_sep + 1));
      }
      for (size_t keep = dir.size();;) {
        std::wstring candidate = (keep > root.size() + 3)
            ? (std::wstring(dir.substr(0, keep)) + L"\\..." + std::wstring(file))
            : (root + L"..." + std::wstring(file));
        if (measure_mixed_width(dc, primary_font, cjk_font, candidate) <= max_width) {
          return candidate;
        }
        if (keep <= root.size() + 3) break;
        const size_t prev = dir.rfind(L'\\', keep - 1);
        keep = (prev == std::wstring_view::npos || prev <= root.size()) ? root.size() : prev;
      }
    }
  }
  if ((flags & (DT_END_ELLIPSIS | DT_PATH_ELLIPSIS)) == 0) {
    return std::wstring(text);
  }
  const std::wstring ellipsis = L"…";
  size_t lo = 0, hi = text.size();
  while (lo < hi) {
    const size_t mid = lo + (hi - lo + 1) / 2;
    size_t len = mid;
    if (len > 0 && len < text.size() &&
        text[len - 1] >= 0xD800 && text[len - 1] <= 0xDBFF) {
      --len;
    }
    const std::wstring cand = std::wstring(text.substr(0, len)) + ellipsis;
    if (measure_mixed_width(dc, primary_font, cjk_font, cand) <= max_width) lo = mid;
    else hi = mid - 1;
  }
  if (lo > 0 && lo < text.size() &&
      text[lo - 1] >= 0xD800 && text[lo - 1] <= 0xDBFF) {
    --lo;
  }
  return std::wstring(text.substr(0, lo)) + ellipsis;
}

void draw_mixed_text(HDC dc, HFONT primary_font, HFONT cjk_font,
                     std::wstring_view text, RECT rect, UINT flags) {
  if (text.empty() || rect.right <= rect.left || rect.bottom <= rect.top) return;
  const std::wstring fitted = fit_mixed_text(dc, primary_font, cjk_font, text,
                                             rect.right - rect.left, flags);
  const auto runs = split_font_runs(dc, primary_font, fitted);
  if (runs.empty()) return;
  const HGDIOBJ saved = SelectObject(dc, primary_font);
  TEXTMETRICW primary_tm{}, cjk_tm{};
  GetTextMetricsW(dc, &primary_tm);
  if (cjk_font) {
    SelectObject(dc, cjk_font);
    GetTextMetricsW(dc, &cjk_tm);
  } else {
    cjk_tm = primary_tm;
  }
  const int total_width = measure_mixed_width(dc, primary_font, cjk_font, fitted);
  int x = rect.left;
  if ((flags & DT_CENTER) != 0) {
    x = rect.left + std::max(0L, ((rect.right - rect.left) - total_width) / 2);
  } else if ((flags & DT_RIGHT) != 0) {
    x = rect.right - total_width;
  }
  const int base_y = (flags & DT_VCENTER) != 0
      ? rect.top + ((rect.bottom - rect.top) - static_cast<int>(primary_tm.tmHeight)) / 2
      : rect.top;
  const int prev_bk = SetBkMode(dc, TRANSPARENT);
  for (const auto& run : runs) {
    SelectObject(dc, (run.use_cjk && cjk_font) ? cjk_font : primary_font);
    const int run_y = (run.use_cjk && cjk_font)
        ? base_y + static_cast<int>(primary_tm.tmAscent) - static_cast<int>(cjk_tm.tmAscent)
        : base_y;
    SIZE sz{};
    GetTextExtentPoint32W(dc, run.text.data(), static_cast<int>(run.text.size()), &sz);
    ExtTextOutW(dc, x, run_y, ETO_CLIPPED, &rect, run.text.data(),
                static_cast<UINT>(run.text.size()), nullptr);
    x += sz.cx;
  }
  SetBkMode(dc, prev_bk);
  SelectObject(dc, saved);
}

void draw_mixed_multiline(HDC dc, HFONT primary_font, HFONT cjk_font,
                          std::wstring_view text, RECT rect, UINT flags) {
  std::vector<std::wstring_view> lines;
  size_t pos = 0;
  while (pos <= text.size()) {
    const size_t eol = text.find(L'\n', pos);
    std::wstring_view line = eol == std::wstring_view::npos
        ? text.substr(pos) : text.substr(pos, eol - pos);
    if (!line.empty() && line.back() == L'\r') line.remove_suffix(1);
    lines.push_back(line);
    if (eol == std::wstring_view::npos) break;
    pos = eol + 1;
  }
  const HGDIOBJ saved = SelectObject(dc, primary_font);
  TEXTMETRICW tm{};
  GetTextMetricsW(dc, &tm);
  SelectObject(dc, saved);
  const int line_h = std::max(1, static_cast<int>(tm.tmHeight + tm.tmExternalLeading));
  const int total_h = static_cast<int>(lines.size()) * line_h;
  int y = (flags & DT_VCENTER) != 0
      ? rect.top + std::max(0, static_cast<int>((rect.bottom - rect.top) - total_h) / 2)
      : rect.top;
  for (const auto& line : lines) {
    RECT row{rect.left, y, rect.right, std::min<LONG>(rect.bottom, y + line_h)};
    draw_mixed_text(dc, primary_font, cjk_font, line, row,
                    (flags & (DT_CENTER | DT_RIGHT | DT_END_ELLIPSIS)) | DT_VCENTER);
    y += line_h;
  }
}

bool draw_combobox_item(const DRAWITEMSTRUCT* draw, HWND window, HFONT primary_font,
                        HFONT cjk_font, bool dark, COLORREF text_color,
                        COLORREF muted_color, COLORREF surface_color) {
  if (!draw || draw->CtlType != ODT_COMBOBOX) return false;
  if (draw->itemState & ODS_COMBOBOXEDIT) {
    InvalidateRect(draw->hwndItem, nullptr, FALSE);
    return true;
  }
  if (draw->itemID == static_cast<UINT>(-1)) return false;
  const bool selected = (draw->itemState & ODS_SELECTED) != 0;
  const bool disabled = (draw->itemState & ODS_DISABLED) != 0;
  COLORREF fg = disabled ? muted_color : text_color;
  {
    const COLORREF bg = selected
        ? (dark ? RGB(58, 96, 148) : GetSysColor(COLOR_HIGHLIGHT))
        : surface_color;
    if (selected) fg = dark ? RGB(245, 248, 252) : GetSysColor(COLOR_HIGHLIGHTTEXT);
    HBRUSH bg_brush = CreateSolidBrush(bg);
    FillRect(draw->hDC, &draw->rcItem, bg_brush);
    DeleteObject(bg_brush);
  }
  const int len = static_cast<int>(SendMessageW(
      draw->hwndItem, CB_GETLBTEXTLEN, draw->itemID, 0));
  if (len > 0) {
    std::wstring text(static_cast<size_t>(len) + 1u, L'\0');
    const int copied = static_cast<int>(SendMessageW(
        draw->hwndItem, CB_GETLBTEXT, draw->itemID,
        reinterpret_cast<LPARAM>(text.data())));
    if (copied > 0) {
      text.resize(static_cast<size_t>(copied));
      RECT tr = draw->rcItem;
      const UINT dpi = GetDpiForWindow(window);
      const int pad_x = MulDiv(8, dpi, 96);
      tr.left += pad_x;
      tr.right -= pad_x;
      SetTextColor(draw->hDC, fg);
      draw_mixed_text(draw->hDC, primary_font, cjk_font, text, tr,
                      DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
    }
  }
  return true;
}

COLORREF tint(COLORREF from, COLORREF to, int percent) {
  const auto mix = [percent](int a, int b) { return a + MulDiv(b - a, percent, 100); };
  return RGB(mix(GetRValue(from), GetRValue(to)), mix(GetGValue(from), GetGValue(to)),
             mix(GetBValue(from), GetBValue(to)));
}

COLORREF outline(bool dark, bool focused = false) {
  if (focused) return dark ? RGB(110, 182, 255) : RGB(0, 112, 214);
  return dark ? RGB(68, 73, 81) : RGB(209, 215, 222);
}

void rounded_box(HDC dc, RECT rc, COLORREF fill, COLORREF border, int radius) {
  HBRUSH brush = CreateSolidBrush(fill);
  HPEN pen = CreatePen(PS_SOLID, 1, border);
  const auto old_brush = SelectObject(dc, brush);
  const auto old_pen = SelectObject(dc, pen);
  RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, radius * 2, radius * 2);
  SelectObject(dc, old_pen);
  SelectObject(dc, old_brush);
  DeleteObject(pen);
  DeleteObject(brush);
}

void draw_combo_chrome(HDC dc, HWND control, RECT rc, bool dark,
                       COLORREF surface_color, COLORREF bg_color,
                       COLORREF text_color, COLORREF muted_color, int btn_w) {
  HBRUSH bg_brush = CreateSolidBrush(bg_color);
  FillRect(dc, &rc, bg_brush);
  DeleteObject(bg_brush);
  const bool disabled = !IsWindowEnabled(control);
  const bool dropped = SendMessageW(control, CB_GETDROPPEDSTATE, 0, 0) != 0;
  const bool hot = GetPropW(control, L"HBHot") != nullptr;
  const bool keyboard = GetFocus() == control && GetPropW(control, L"HBKeyboard");
  const UINT dpi = GetDpiForWindow(control);
  const COLORREF fill_color = disabled
      ? (dark ? RGB(30, 33, 38) : RGB(240, 242, 245))
      : dropped ? (dark ? RGB(45, 51, 59) : RGB(230, 236, 244))
      : hot ? (dark ? RGB(42, 47, 55) : RGB(248, 250, 252))
      : surface_color;
  const COLORREF border_color = disabled
      ? (dark ? RGB(58, 63, 70) : RGB(208, 214, 220))
      : dropped || keyboard ? outline(dark, true)
      : hot ? tint(outline(dark), text_color, 25) : outline(dark);
  rounded_box(dc, rc, fill_color, border_color, 4);
  const int cx = rc.right - btn_w / 2 - MulDiv(1, dpi, 96);
  const int cy = (rc.top + rc.bottom) / 2 + MulDiv(1, dpi, 96);
  const int arm = MulDiv(4, dpi, 96);
  const int drop = MulDiv(2, dpi, 96);
  HPEN arrow_pen = CreatePen(PS_SOLID, std::max(1, MulDiv(15, dpi, 960)),
                             disabled ? muted_color : text_color);
  const HGDIOBJ prev_pen = SelectObject(dc, arrow_pen);
  const POINT pts[3] = {{cx - arm, cy - drop}, {cx, cy + drop}, {cx + arm, cy - drop}};
  Polyline(dc, pts, 3);
  SelectObject(dc, prev_pen);
  DeleteObject(arrow_pen);
}

std::pair<LRESULT, LRESULT> measure_native_combo_heights(HFONT font, UINT dpi) {
  HWND probe = CreateWindowExW(0, WC_COMBOBOXW, L"", CBS_DROPDOWNLIST,
                               0, 0, 120, 200, nullptr, nullptr,
                               GetModuleHandleW(nullptr), nullptr);
  LRESULT sel_h = MulDiv(16, dpi, 96);
  LRESULT list_h = MulDiv(20, dpi, 96);
  if (probe) {
    if (font) SendMessageW(probe, WM_SETFONT, reinterpret_cast<WPARAM>(font), FALSE);
    sel_h = SendMessageW(probe, CB_GETITEMHEIGHT, static_cast<WPARAM>(-1), 0);
    list_h = SendMessageW(probe, CB_GETITEMHEIGHT, 0, 0);
    DestroyWindow(probe);
  }
  return {sel_h, list_h};
}

std::wstring widen(const std::string& input) {
  if (input.empty()) return {};
  const int count = MultiByteToWideChar(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0);
  std::wstring output(static_cast<size_t>(count), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), output.data(), count);
  return output;
}

std::string narrow(const std::wstring& input) {
  if (input.empty()) return {};
  const int count = WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0, nullptr, nullptr);
  std::string output(static_cast<size_t>(count), '\0');
  WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), output.data(), count, nullptr, nullptr);
  return output;
}

void layout(AppState* state, int width, int height);
void update_mode_ui(AppState* state, bool restore_saved_gamut = true);
void set_rich_editable_text(AppState* state, HWND rich, const std::wstring& text);
void cancel_task_edit(AppState* state);

void open_folder_for(HWND owner, const std::filesystem::path& path, bool select_file) {
  if (path.empty()) return;
  if (select_file) {
    const std::wstring args = L"/select,\"" + path.wstring() + L"\"";
    ShellExecuteW(owner, L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
  } else {
    ShellExecuteW(owner, L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  }
}

bool system_prefers_dark() {
  DWORD value = 1;
  DWORD size = sizeof(value);
  if (RegGetValueW(HKEY_CURRENT_USER,
                   L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                   L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS) {
    return false;
  }
  return value == 0;
}

void set_rich_selection_format(HWND rich, const wchar_t* family, COLORREF color) {
  CHARFORMAT2W cf{};
  cf.cbSize = sizeof(cf);
  cf.dwMask = CFM_FACE | CFM_SIZE | CFM_COLOR | CFM_BOLD | CFM_ITALIC | CFM_UNDERLINE | CFM_STRIKEOUT;
  cf.yHeight = 200;
  cf.crTextColor = color;
  wcsncpy_s(cf.szFaceName, family, _TRUNCATE);
  SendMessageW(rich, EM_SETCHARFORMAT, SCF_SELECTION, reinterpret_cast<LPARAM>(&cf));
}

void append_rich_mixed(HWND rich, std::wstring_view visible_text,
                       HFONT primary_font, COLORREF color) {
  if (!rich || visible_text.empty()) return;
  HDC dc = GetDC(rich);
  const auto runs = split_font_runs(dc, primary_font, visible_text);
  if (dc) ReleaseDC(rich, dc);
  const wchar_t* eng_family = ui_english_font_family();
  const wchar_t* cjk_family = ui_cjk_font_family();
  for (const auto& run : runs) {
    CHARRANGE at_end{std::numeric_limits<LONG>::max(), std::numeric_limits<LONG>::max()};
    SendMessageW(rich, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&at_end));
    set_rich_selection_format(rich, run.use_cjk ? cjk_family : eng_family, color);
    std::wstring chunk(run.text);
    SendMessageW(rich, EM_REPLACESEL, FALSE, reinterpret_cast<LPARAM>(chunk.c_str()));
  }
}

void set_rich_text_mixed(HWND rich, std::wstring_view visible_text,
                         HFONT primary_font, COLORREF color, bool preserve_scroll) {
  if (!rich) return;
  CHARRANGE saved_sel{0, 0};
  LRESULT first_line = 0;
  if (preserve_scroll) {
    SendMessageW(rich, EM_EXGETSEL, 0, reinterpret_cast<LPARAM>(&saved_sel));
    first_line = SendMessageW(rich, EM_GETFIRSTVISIBLELINE, 0, 0);
  }
  SendMessageW(rich, WM_SETREDRAW, FALSE, 0);
  const LRESULT prev_mask = SendMessageW(rich, EM_GETEVENTMASK, 0, 0);
  if ((prev_mask & ENM_CHANGE) != 0) {
    SendMessageW(rich, EM_SETEVENTMASK, 0, prev_mask & ~ENM_CHANGE);
  }
  SetWindowTextW(rich, L"");
  append_rich_mixed(rich, visible_text, primary_font, color);
  if ((prev_mask & ENM_CHANGE) != 0) {
    SendMessageW(rich, EM_SETEVENTMASK, 0, prev_mask);
  }
  if (preserve_scroll) {
    SendMessageW(rich, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&saved_sel));
    const LRESULT now_line = SendMessageW(rich, EM_GETFIRSTVISIBLELINE, 0, 0);
    if (first_line != now_line) {
      SendMessageW(rich, EM_LINESCROLL, 0, first_line - now_line);
    }
  } else {
    CHARRANGE start_sel{0, 0};
    SendMessageW(rich, EM_EXSETSEL, 0, reinterpret_cast<LPARAM>(&start_sel));
    SendMessageW(rich, EM_LINESCROLL, 0, -SendMessageW(rich, EM_GETFIRSTVISIBLELINE, 0, 0));
  }
  SendMessageW(rich, WM_SETREDRAW, TRUE, 0);
  InvalidateRect(rich, nullptr, TRUE);
}

void refresh_rich_mixed_style(HWND rich, HFONT primary_font, COLORREF bg, COLORREF fg) {
  if (!rich) return;
  SendMessageW(rich, EM_SETBKGNDCOLOR, 0, static_cast<LPARAM>(bg));
  CHARFORMAT2W def_cf{};
  def_cf.cbSize = sizeof(def_cf);
  def_cf.dwMask = CFM_FACE | CFM_SIZE | CFM_COLOR | CFM_BOLD | CFM_ITALIC;
  def_cf.yHeight = 200;
  def_cf.crTextColor = fg;
  wcsncpy_s(def_cf.szFaceName, ui_english_font_family(), _TRUNCATE);
  SendMessageW(rich, EM_SETCHARFORMAT, SCF_DEFAULT, reinterpret_cast<LPARAM>(&def_cf));
  const int len = GetWindowTextLengthW(rich);
  if (len <= 0) return;
  std::wstring current(static_cast<size_t>(len) + 1u, L'\0');
  GetWindowTextW(rich, current.data(), len + 1);
  current.resize(static_cast<size_t>(len));
  set_rich_text_mixed(rich, current, primary_font, fg, true);
}

constexpr int kComboRows = 7;

void size_combo_items(HWND combo, LRESULT selection, LRESULT item) {
  SendMessageW(combo, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), selection);
  SendMessageW(combo, CB_SETITEMHEIGHT, 0, item);
  SendMessageW(combo, CB_SETMINVISIBLE, kComboRows, 0);
}

int combo_full_height(HWND combo) {
  RECT bounds{};
  GetWindowRect(combo, &bounds);
  const int item = static_cast<int>(SendMessageW(combo, CB_GETITEMHEIGHT, 0, 0));
  return static_cast<int>(bounds.bottom - bounds.top) + kComboRows * item + 2 * GetSystemMetrics(SM_CYBORDER);
}

void apply_fonts(AppState* state) {
  const wchar_t* english_family = ui_english_font_family();
  const wchar_t* cjk_family = ui_cjk_font_family();
  const UINT dpi = GetDpiForWindow(state->window);
  const int pixels = -MulDiv(10, dpi, 72);
  const int small_pixels = -MulDiv(9, dpi, 72);
  HFONT next = CreateFontW(pixels, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                           DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                           CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                           english_family);
  HFONT next_cjk = CreateFontW(pixels, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                               DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                               CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                               cjk_family);
  HFONT next_small = CreateFontW(small_pixels, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                 DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                                 english_family);
  HFONT next_small_cjk = CreateFontW(small_pixels, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                     DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                     CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                                     cjk_family);
  HFONT next_title = CreateFontW(-MulDiv(12, dpi, 72), 0, 0, 0, FW_BOLD,
                                 FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                 CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                                 english_family);
  HFONT next_version = CreateFontW(pixels, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                   DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                   CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                                   english_family);
  if (!next || !next_cjk || !next_small || !next_small_cjk || !next_title || !next_version) {
    if (next) DeleteObject(next);
    if (next_cjk) DeleteObject(next_cjk);
    if (next_small) DeleteObject(next_small);
    if (next_small_cjk) DeleteObject(next_small_cjk);
    if (next_title) DeleteObject(next_title);
    if (next_version) DeleteObject(next_version);
    return;
  }
  const auto [combo_sel_h, combo_list_h] = measure_native_combo_heights(next, dpi);
  struct FontUpdate {
    HWND title;
    HWND version;
    HFONT font;
    LRESULT combo_sel_h;
    LRESULT combo_list_h;
  };
  FontUpdate update{state->title, state->version, next, combo_sel_h, combo_list_h};
  EnumChildWindows(state->window, [](HWND child, LPARAM parameter) -> BOOL {
    const auto* update = reinterpret_cast<const FontUpdate*>(parameter);
    if (child != update->title && child != update->version) {
      SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(update->font), TRUE);
      wchar_t cls[64]{};
      GetClassNameW(child, cls, 64);
      if (_wcsicmp(cls, L"ComboBox") == 0) {
        size_combo_items(child, update->combo_sel_h, update->combo_list_h);
      }
    }
    return TRUE;
  }, reinterpret_cast<LPARAM>(&update));
  SendMessageW(state->title, WM_SETFONT, reinterpret_cast<WPARAM>(next_title), TRUE);
  SendMessageW(state->version, WM_SETFONT, reinterpret_cast<WPARAM>(next_version), TRUE);
  state->files_view.set_height(MulDiv(30, dpi, 96));
  state->tasks_view.set_height(MulDiv(52, dpi, 96));
  if (state->font) DeleteObject(state->font);
  if (state->cjk_font) DeleteObject(state->cjk_font);
  if (state->small_font) DeleteObject(state->small_font);
  if (state->small_cjk_font) DeleteObject(state->small_cjk_font);
  if (state->title_font) DeleteObject(state->title_font);
  if (state->version_font) DeleteObject(state->version_font);
  state->font = next;
  state->cjk_font = next_cjk;
  state->small_font = next_small;
  state->small_cjk_font = next_small_cjk;
  state->title_font = next_title;
  state->version_font = next_version;
  if (state->edit_workbench) state->edit_workbench->set_fonts(next, next_cjk, next_small);
  refresh_rich_mixed_style(state->inspector, state->font, state->surface_color, state->text_color);
  refresh_rich_mixed_style(state->log, state->font, state->surface_color, state->text_color);
  refresh_rich_mixed_style(state->base_name, state->font, state->surface_color, state->text_color);
  refresh_rich_mixed_style(state->name_suffix, state->font, state->surface_color, state->text_color);
  RECT rect{};
  GetClientRect(state->window, &rect);
  layout(state, rect.right, rect.bottom);
  InvalidateRect(state->window, nullptr, TRUE);
}

void apply_theme(AppState* state) {
  state->dark = state->appearance == 0 ? system_prefers_dark() : state->appearance == 2;
  state->background_color = state->dark ? RGB(25, 27, 30) : RGB(243, 245, 247);
  state->surface_color = state->dark ? RGB(34, 37, 42) : RGB(255, 255, 255);
  state->text_color = state->dark ? RGB(235, 239, 243) : RGB(28, 35, 43);
  state->muted_text_color = state->dark ? RGB(166, 176, 186) : RGB(92, 104, 116);
  if (state->background_brush) DeleteObject(state->background_brush);
  if (state->surface_brush) DeleteObject(state->surface_brush);
  state->background_brush = CreateSolidBrush(state->background_color);
  state->surface_brush = CreateSolidBrush(state->surface_color);
  if (state->edit_workbench) {
    state->edit_workbench->set_theme(state->dark, state->background_color,
        state->surface_color, state->text_color, state->muted_text_color);
  }
  for (auto* view : {&state->files_view, &state->tasks_view}) {
    view->theme(state->background_color, state->surface_color, outline(state->dark),
                state->muted_text_color, outline(state->dark, true));
  }
  const BOOL dark_title = state->dark ? TRUE : FALSE;
  DwmSetWindowAttribute(state->window, 20, &dark_title, sizeof(dark_title));
  EnumChildWindows(state->window, [](HWND child, LPARAM parameter) -> BOOL {
    const bool dark = parameter != 0;
    SetWindowTheme(child, dark ? L"DarkMode_Explorer" : L"Explorer", nullptr);
    wchar_t cls[32]{};
    GetClassNameW(child, cls, 32);
    if (!_wcsicmp(cls, WC_COMBOBOXW)) hdrbridge::desktop::theme_combo_list(child, dark);
    return TRUE;
  }, state->dark ? 1 : 0);
  refresh_rich_mixed_style(state->inspector, state->font, state->surface_color, state->text_color);
  refresh_rich_mixed_style(state->log, state->font, state->surface_color, state->text_color);
  refresh_rich_mixed_style(state->base_name, state->font, state->surface_color, state->text_color);
  refresh_rich_mixed_style(state->name_suffix, state->font, state->surface_color, state->text_color);
  SendMessageW(state->progress, PBM_SETBARCOLOR, 0,
               state->dark ? RGB(92, 151, 224) : RGB(45, 112, 190));
  InvalidateRect(state->window, nullptr, TRUE);
}

std::optional<DWORD> read_layout_value(const wchar_t* name) {
  DWORD value = 0;
  DWORD size = sizeof(value);
  if (RegGetValueW(HKEY_CURRENT_USER, kLayoutRegistryPath, name,
                   RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS) {
    return std::nullopt;
  }
  return value;
}

void write_layout_value(HKEY key, const wchar_t* name, DWORD value) {
  RegSetValueExW(key, name, 0, REG_DWORD,
                 reinterpret_cast<const BYTE*>(&value), sizeof(value));
}

std::int64_t now_epoch_ms() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(
      std::chrono::system_clock::now().time_since_epoch()).count();
}

std::int64_t read_layout_qword(const wchar_t* name) {
  std::uint64_t value = 0;
  DWORD size = sizeof(value);
  if (RegGetValueW(HKEY_CURRENT_USER, kLayoutRegistryPath, name,
                   RRF_RT_REG_QWORD, nullptr, &value, &size) != ERROR_SUCCESS) {
    return 0;
  }
  return static_cast<std::int64_t>(value);
}

void write_layout_qword(const wchar_t* name, std::int64_t value) {
  HKEY key = nullptr;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, kLayoutRegistryPath, 0, nullptr, 0,
                      KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
    return;
  }
  const auto raw = static_cast<std::uint64_t>(value);
  RegSetValueExW(key, name, 0, REG_QWORD,
                 reinterpret_cast<const BYTE*>(&raw), sizeof(raw));
  RegCloseKey(key);
}

std::string read_layout_utf8(const wchar_t* name) {
  DWORD size = 0;
  if (RegGetValueW(HKEY_CURRENT_USER, kLayoutRegistryPath, name,
                   RRF_RT_REG_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS ||
      size < sizeof(wchar_t)) {
    return {};
  }
  std::wstring value(size / sizeof(wchar_t), L'\0');
  if (RegGetValueW(HKEY_CURRENT_USER, kLayoutRegistryPath, name,
                   RRF_RT_REG_SZ, nullptr, value.data(), &size) != ERROR_SUCCESS) {
    return {};
  }
  while (!value.empty() && value.back() == L'\0') value.pop_back();
  return narrow(value);
}

void write_layout_utf8(const wchar_t* name, const std::string& utf8) {
  HKEY key = nullptr;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, kLayoutRegistryPath, 0, nullptr, 0,
                      KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
    return;
  }
  if (utf8.empty()) {
    RegDeleteValueW(key, name);
  } else {
    const std::wstring wide = widen(utf8);
    RegSetValueExW(key, name, 0, REG_SZ,
                   reinterpret_cast<const BYTE*>(wide.c_str()),
                   static_cast<DWORD>((wide.size() + 1) * sizeof(wchar_t)));
  }
  RegCloseKey(key);
}

void load_split_layout(AppState* state) {
  if (const auto value = read_layout_value(L"RightPanelWidth")) {
    state->right_panel_width = static_cast<int>(*value);
  }
  if (const auto value = read_layout_value(L"TriLeftWidth")) {
    state->tri_left_width = static_cast<int>(*value);
  }
  if (const auto value = read_layout_value(L"TriRightWidth")) {
    state->tri_right_width = static_cast<int>(*value);
  }
  state->activity_collapsed = read_layout_value(L"ActivityCollapsed").value_or(0) != 0;
  state->activity_angle = state->activity_collapsed ? 0 : 90;
  if (const auto value = read_layout_value(L"ActivityPanelHeight")) {
    state->activity_panel_height = static_cast<int>(*value);
  }
  if (const auto value = read_layout_value(L"FilesPanelHeight")) {
    state->files_panel_height = static_cast<int>(*value);
  }
  if (const auto value = read_layout_value(L"PreviewEnabled")) {
    state->preview_enabled = (*value != 0);
  }
}

int saved_index(const wchar_t* name, int fallback, int maximum) {
  if (const auto value = read_layout_value(name)) {
    return std::clamp(static_cast<int>(*value), 0, maximum);
  }
  return fallback;
}

std::wstring control_text(HWND control);

std::wstring default_suffix_for_format(int format_index, int transfer_index, int depth = 10) {
  switch (format_index) {
    case 0: return L"_ultrahdr";
    case 1: return transfer_index == 1 ? L"_hdr-hlg" : L"_hdr-pq16";
    case 2: return L"_hdr-pq16";
    case 3: return transfer_index == 2 ? L"_gainmap" :
        transfer_index == 1 ? L"_hlg16" : L"_pq16";
    case 4: return L"_scrgb-fp16";
    case kHeif:
    case 5: return transfer_index == 2 ? L"_gainmap" :
        (transfer_index == 1 ? L"_direct-hlg" : L"_direct-pq") + std::to_wstring(depth);
    case kExr: return L"_linear";
    case 6: return L"_gainmap";
    default: return L"_ultrahdr";
  }
}

AppState::DesktopFormatOptions default_format_options(int format) {
  AppState::DesktopFormatOptions opt;
  constexpr int kDefaultQuality[] = {95, 4, 6, 95, 95, 95, 95, 0, 0, 4, 90};
  const int idx = std::clamp(format, 0, kHeif);
  opt.quality = kDefaultQuality[idx];
  if (idx == kHeif) opt.gainmap.chroma = "420";
  opt.frame_png_compression = 4;
  opt.frame_avif_quality = 95;
  opt.transfer = 0;
  opt.scale_index = 2;
  opt.channels = 1;
  opt.extraction = 0;
  opt.lossless = idx == 1 || idx == 2 || idx == 3 || idx == 4;
  opt.compressed = true;
  opt.exif = true;
  opt.xmp = true;
  opt.direct_gamut = "rec2020";
  opt.gainmap_gamut = "p3";
  opt.frame_format = "jpeg";
  opt.suffix = default_suffix_for_format(idx, opt.transfer, opt.direct.depth);
  return opt;
}

bool is_gainmap_options(int format, const AppState::DesktopFormatOptions& opt) {
  return format == 0 || ((format == 3 || format == 5 || format == kHeif) && opt.transfer == 2);
}

bool has_selectable_gamut(int format, const AppState::DesktopFormatOptions&) {
  return format == kExr || format == 1 || format == 2 || format == 3 || format == 5 || format == kHeif;
}

std::string active_gamut_for(int format, const AppState::DesktopFormatOptions& opt) {
  if (format == 0) return "p3";
  return is_gainmap_options(format, opt) ? opt.gainmap_gamut : opt.direct_gamut;
}

void set_active_gamut(int format, AppState::DesktopFormatOptions& opt,
                      const std::string& gamut) {
  if (format == 0) return;
  if (is_gainmap_options(format, opt)) opt.gainmap_gamut = gamut;
  else opt.direct_gamut = gamut;
}

bool is_effective_lossless(int format, const AppState::DesktopFormatOptions& opt) {
  return format == kExr || format == 1 || format == 2 || ((format == 3 || format == 4) && opt.lossless);
}

bool is_compression_slider(int format, const AppState::DesktopFormatOptions&) {
  return format == kExr || format == 1 || format == 2;
}

LRESULT CALLBACK quality_slider_subclass(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                         UINT_PTR id, DWORD_PTR) {
  if (msg == WM_NCDESTROY) {
    RemoveWindowSubclass(hwnd, quality_slider_subclass, id);
  } else if (msg == WM_LBUTTONDOWN || msg == WM_KEYDOWN || msg == WM_MOUSEWHEEL) {
    const auto& scale = SendMessageW(hwnd, TBM_GETRANGEMAX, 0, 0) == 9
        ? hdrbridge::desktop::kCompressionScale : hdrbridge::desktop::kQualityScale;
    const int cur = static_cast<int>(SendMessageW(hwnd, TBM_GETPOS, 0, 0));
    std::optional<double> next;
    if (msg == WM_KEYDOWN) {
      next = scale.key_value(cur, wp, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
    } else if (msg == WM_MOUSEWHEEL) {
      const short delta = GET_WHEEL_DELTA_WPARAM(wp);
      if (delta) next = scale.advance(cur, delta > 0, scale.step);
    } else {
      RECT thumb{};
      SendMessageW(hwnd, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
      const int x = GET_X_LPARAM(lp);
      if (x < thumb.left || x > thumb.right) {
        SetFocus(hwnd);
        next = scale.advance(cur, x > thumb.right, scale.step);
      }
    }
    if (next) {
      const int value = static_cast<int>(*next);
      if (value != cur) {
        SendMessageW(hwnd, TBM_SETPOS, TRUE, value);
        SendMessageW(GetParent(hwnd), WM_HSCROLL, MAKEWPARAM(TB_THUMBPOSITION, value),
                     reinterpret_cast<LPARAM>(hwnd));
      }
      return 0;
    }
  }
  return DefSubclassProc(hwnd, msg, wp, lp);
}

int& active_encoding_value(int, AppState::DesktopFormatOptions& opt) {
  return opt.quality;
}

int active_encoding_value(int, const AppState::DesktopFormatOptions& opt) {
  return opt.quality;
}

void carry_custom_suffix(int previous_format, const AppState::DesktopFormatOptions& previous,
                         int target_format, AppState::DesktopFormatOptions& target) {
  if (previous_format != target_format &&
      previous.suffix != default_suffix_for_format(previous_format, previous.transfer, previous.direct.depth)) {
    target.suffix = previous.suffix;
  }
}

void load_conversion_settings(AppState* state) {
  for (int i : kFormatOrder) {
    state->format_options[static_cast<size_t>(i)] = default_format_options(i);
  }
  state->active_format = 0;
  state->photo_frame_enabled=false;
  state->edit_workbench->set_frame_preview(false);
  state->use_suffix_enabled = true;

  auto json_int = [](const nlohmann::json& obj, const char* key, int fallback) {
    const auto it = obj.find(key);
    if (it != obj.end() && it->is_number_integer()) {
      const auto raw_val = it->get<std::int64_t>();
      return static_cast<int>(std::clamp<std::int64_t>(
          raw_val, std::numeric_limits<int>::min(), std::numeric_limits<int>::max()));
    }
    return fallback;
  };
  auto json_bool = [](const nlohmann::json& obj, const char* key, bool fallback) {
    const auto it = obj.find(key);
    return (it != obj.end() && it->is_boolean()) ? it->get<bool>() : fallback;
  };
  auto json_string = [](const nlohmann::json& obj, const char* key,
                        const std::string& fallback) {
    const auto it = obj.find(key);
    return (it != obj.end() && it->is_string()) ? it->get<std::string>() : fallback;
  };

  const int schema = saved_index(L"SettingsSchemaVersion", 0, 10);
  bool loaded_v3 = false;
  if (schema >= 3) {
    const std::string raw = read_layout_utf8(L"FormatSettingsJson");
    if (!raw.empty()) {
      try {
        const auto parsed = nlohmann::json::parse(raw, nullptr, false);
        if (parsed.is_object()) {
          loaded_v3 = true;
          const int raw_format = json_int(parsed, "activeFormat", 0);
          state->active_format = ((raw_format >= 0 && raw_format <= 6) || raw_format == kExr || raw_format == kHeif) ? raw_format : 0;
          state->use_suffix_enabled = json_bool(parsed, "useSuffix", true);
          const auto formats_it = parsed.find("formats");
          if (formats_it != parsed.end() && formats_it->is_array()) {
            const auto& formats = *formats_it;
            for (size_t i = 0; i < formats.size() && i <= kHeif; ++i) {
              if (!formats[i].is_object()) continue;
              const auto& entry = formats[i];
              auto& opt = state->format_options[i];
              const int max_transfer = (i == 3 || i == 5 || i == kHeif) ? 2 : ((i == 1 || i == kExr) ? 1 : 0);
              opt.transfer = std::clamp(json_int(entry, "transfer", opt.transfer), 0, max_transfer);
              opt.quality = std::clamp(json_int(entry, "quality", opt.quality), 1,
                                       (i == 1 || i == 2 || i == kExr) ? 9 : 100);
              if (i == 5 || i == kHeif) {
                auto load = [&](auto& enc, const char* depth, const char* chroma, bool allow8) {
                  const int bits = json_int(entry, depth, 10);
                  enc.depth = bits == 12 || (allow8 && bits == 8) ? bits : 10;
                  if (entry.contains(chroma) && (entry[chroma] == "444" || entry[chroma] == "422" || entry[chroma] == "420"))
                    enc.chroma = entry[chroma].get<std::string>();
                };
                load(opt.direct, "directDepth", "directChroma", false);
                load(opt.gainmap, "gainmapDepth", "gainmapChroma", i == kHeif);
              }
              opt.scale_index = std::clamp(json_int(entry, "scaleIndex", opt.scale_index), 0, 2);
              opt.channels = std::clamp(json_int(entry, "channels", opt.channels), 0, 1);
              opt.extraction = std::clamp(json_int(entry, "extraction", opt.extraction), 0, 3);
              opt.lossless = json_bool(entry, "lossless", opt.lossless);
              opt.compressed = json_bool(entry, "compressed", opt.compressed);
              opt.exif = json_bool(entry, "exif", opt.exif);
              opt.xmp = json_bool(entry, "xmp", opt.xmp);
              const std::string dg = json_string(entry, "directGamut", opt.direct_gamut);
              if (dg == "rec2020" || dg == "p3" || (i == kExr && std::find(std::begin(kExrSpaces), std::end(kExrSpaces), dg) != std::end(kExrSpaces))) opt.direct_gamut = dg;
              const std::string gg = json_string(entry, "gainmapGamut", opt.gainmap_gamut);
              if (gg == "rec2020" || gg == "p3") opt.gainmap_gamut = gg;
              const auto suffix_it = entry.find("suffix");
              if (suffix_it != entry.end() && suffix_it->is_string()) {
                opt.suffix = widen(suffix_it->get<std::string>());
              } else {
                opt.suffix = default_suffix_for_format(static_cast<int>(i), opt.transfer, opt.direct.depth);
              }
            }
          }
        }
      } catch (...) {
        for (int i : kFormatOrder) {
          state->format_options[static_cast<size_t>(i)] = default_format_options(i);
        }
        state->active_format = 0;
        state->use_suffix_enabled = true;
        loaded_v3 = false;
      }
    }
  }
  if (!loaded_v3) {
    const bool legacy_order = schema < 2;
    int saved_format = saved_index(L"OutputFormat", 0, 7);
    if (legacy_order && saved_format < 7) {
      constexpr int migrated_format[] = {0, 1, 3, 4, 5, 2, 6};
      saved_format = migrated_format[saved_format];
    }
    state->active_format = (saved_format >= 0 && saved_format <= 6) ? saved_format : 0;
    state->use_suffix_enabled = saved_index(L"UseSuffix", 1, 1) != 0;
    const int legacy_transfer = saved_index(L"OutputTransfer", 0, 2);
    const int legacy_gamut_cicp = saved_index(L"OutputGamutCicp", 9, 12);
    const int normal_scale = saved_index(L"GainMapResolution", 2, 2);
    const int uhdr_channels = saved_index(L"GainMapChannels", 1, 1);
    const bool copy_exif = saved_index(L"CopyExif", 1, 1) != 0;
    const bool copy_xmp = saved_index(L"CopyXmp", 1, 1) != 0;
    const bool lossless = saved_index(L"Lossless", 1, 1) != 0;
    const bool tiff_compressed = saved_index(L"TiffCompressed", 1, 1) != 0;
    const int gm_export = saved_index(L"GainMapExportFormat", 0, 3);
    constexpr size_t legacy_index_for_new[] = {0, 1, 5, 2, 3, 4, 6};
    std::array<int, 9> legacy_enc{95, 4, 6, 95, 95, 95, 95, 95, 4};
    for (size_t index = 0; index < legacy_enc.size(); ++index) {
      const size_t stored_index = legacy_order && index < 7 ? legacy_index_for_new[index] : index;
      const std::wstring name = L"EncodingValue" + std::to_wstring(stored_index);
      if (const auto value = read_layout_value(name.c_str())) {
        const bool compression = index == 1 || index == 2 || index == 8;
        legacy_enc[index] = std::clamp(static_cast<int>(*value), 1, compression ? 9 : 100);
      }
    }
    for (int i = 0; i < 7; ++i) {
      auto& opt = state->format_options[static_cast<size_t>(i)];
      opt.quality = legacy_enc[static_cast<size_t>(i)];
      opt.frame_png_compression = legacy_enc[8];
      opt.scale_index = normal_scale;
      opt.channels = i == 0 ? uhdr_channels : 1;
      opt.exif = copy_exif;
      opt.xmp = copy_xmp;
      opt.compressed = tiff_compressed;
      opt.extraction = gm_export;
      if (i == 3 || i == 4) opt.lossless = lossless;
      if (i == saved_format) {
        const int max_transfer = (i == 3 || i == 5 || i == kHeif) ? 2 : (i == 1 ? 1 : 0);
        opt.transfer = std::clamp(legacy_transfer, 0, max_transfer);
        if (legacy_gamut_cicp == 12 || legacy_gamut_cicp == 9) {
          if (is_gainmap_options(i, opt)) opt.gainmap_gamut = legacy_gamut_cicp == 12 ? "p3" : "rec2020";
          else opt.direct_gamut = legacy_gamut_cicp == 12 ? "p3" : "rec2020";
        }
      }
      opt.suffix = default_suffix_for_format(i, opt.transfer, opt.direct.depth);
    }
  }
  select_format(state->format, state->active_format);
  SendMessageW(state->use_suffix, BM_SETCHECK,
               state->use_suffix_enabled ? BST_CHECKED : BST_UNCHECKED, 0);
  state->last_encoding_format = -1;
}

void reset_conversion_settings(AppState* state) {
  cancel_task_edit(state);
  state->editing_task = -1;
  state->has_main_backup = false;
  for (int i : kFormatOrder) {
    state->format_options[static_cast<size_t>(i)] = default_format_options(i);
  }
  state->active_format = 0;
  state->photo_frame_enabled=false;
  state->edit_workbench->set_frame_preview(false);
  state->use_suffix_enabled = true;
  state->last_encoding_format = -1;
  select_format(state->format, 0);
  SendMessageW(state->use_suffix, BM_SETCHECK, BST_CHECKED, 0);
  state->updating_suffix_ui = true;
  set_rich_editable_text(state, state->name_suffix, L"_ultrahdr");
  state->updating_suffix_ui = false;
  update_mode_ui(state, false);
}

void save_layout(AppState* state) {
  HKEY key = nullptr;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, kLayoutRegistryPath, 0, nullptr, 0,
                      KEY_SET_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
    return;
  }
  write_layout_value(key, L"RightPanelWidth", static_cast<DWORD>(state->right_panel_width));
  write_layout_value(key, L"TriLeftWidth", static_cast<DWORD>(state->tri_left_width));
  write_layout_value(key, L"TriRightWidth", static_cast<DWORD>(state->tri_right_width));
  write_layout_value(key, L"ActivityCollapsed", state->activity_collapsed);
  write_layout_value(key, L"ActivityPanelHeight", static_cast<DWORD>(state->activity_panel_height));
  write_layout_value(key, L"FilesPanelHeight", static_cast<DWORD>(state->files_panel_height));
  write_layout_value(key, L"PreviewEnabled", state->preview_enabled ? 1u : 0u);
  // If closing mid-task-edit, persist the main page's backed-up defaults rather than the task draft.
  auto saved_options = state->has_main_backup ? state->backup_format_options : state->format_options;
  const int format_index = state->has_main_backup
      ? state->backup_active_format
      : std::clamp(selected_format(state->format), 0, kHeif);
  const bool use_suffix_to_save = state->has_main_backup
      ? state->backup_use_suffix
      : (SendMessageW(state->use_suffix, BM_GETCHECK, 0, 0) == BST_CHECKED);
  if (!state->has_main_backup) {
    state->active_format = format_index;
    auto& active = state->format_options[static_cast<size_t>(format_index)];
    active.suffix = control_text(state->name_suffix);
    state->use_suffix_enabled = use_suffix_to_save;
    if (state->last_encoding_format == format_index) {
      const bool compression = is_compression_slider(format_index, active);
      active_encoding_value(format_index, active) = std::clamp(
          static_cast<int>(SendMessageW(state->quality, TBM_GETPOS, 0, 0)),
          1, compression ? 9 : 100);
    }
    saved_options = state->format_options;
  }
  nlohmann::json payload;
  payload["activeFormat"] = format_index;
  payload["useSuffix"] = use_suffix_to_save;
  nlohmann::json formats = nlohmann::json::array();
  for (size_t i = 0; i <= kHeif; ++i) {
    const auto& opt = saved_options[i];
    formats.push_back({
        {"quality", opt.quality},
        {"framePngCompression", opt.frame_png_compression},
        {"frameAvifQuality", opt.frame_avif_quality},
        {"transfer", opt.transfer},
        {"directDepth", opt.direct.depth}, {"directChroma", opt.direct.chroma},
        {"gainmapDepth", opt.gainmap.depth}, {"gainmapChroma", opt.gainmap.chroma},
        {"scaleIndex", opt.scale_index},
        {"channels", opt.channels},
        {"extraction", opt.extraction},
        {"lossless", opt.lossless},
        {"compressed", opt.compressed},
        {"exif", opt.exif},
        {"xmp", opt.xmp},
        {"directGamut", opt.direct_gamut},
        {"gainmapGamut", opt.gainmap_gamut},
        {"frameFormat", opt.frame_format},
        {"suffix", narrow(opt.suffix)},
    });
  }
  payload["formats"] = std::move(formats);
  write_layout_value(key, L"SettingsSchemaVersion", 3);
  write_layout_utf8(L"FormatSettingsJson", payload.dump());
  write_layout_value(key, L"OutputFormat", static_cast<DWORD>(format_index));
  write_layout_value(key, L"UseSuffix", use_suffix_to_save ? 1 : 0);
  WINDOWPLACEMENT placement = state->preview_fullscreen
      ? state->fs_saved_placement : WINDOWPLACEMENT{sizeof(WINDOWPLACEMENT)};
  if (state->preview_fullscreen || GetWindowPlacement(state->window, &placement)) {
    const RECT& rect = placement.rcNormalPosition;
    nlohmann::json wp = {
        {"left", rect.left},
        {"top", rect.top},
        {"width", rect.right - rect.left},
        {"height", rect.bottom - rect.top},
    };
    write_layout_utf8(L"WindowPlacementV2", wp.dump());
  }
  RegCloseKey(key);
}

void restore_window_bounds(HWND window) {
  std::optional<RECT> restored_screen_bounds;
  const std::string raw = read_layout_utf8(L"WindowPlacementV2");
  if (!raw.empty()) {
    try {
      const auto parsed = nlohmann::json::parse(raw, nullptr, false);
      if (parsed.is_object() &&
          parsed.contains("left") && parsed["left"].is_number_integer() &&
          parsed.contains("top") && parsed["top"].is_number_integer() &&
          parsed.contains("width") && parsed["width"].is_number_integer() &&
          parsed.contains("height") && parsed["height"].is_number_integer()) {
        const auto left = parsed["left"].get<std::int64_t>();
        const auto top = parsed["top"].get<std::int64_t>();
        const auto width = parsed["width"].get<std::int64_t>();
        const auto height = parsed["height"].get<std::int64_t>();
        constexpr auto lower = std::numeric_limits<LONG>::min();
        constexpr auto upper = std::numeric_limits<LONG>::max();
        if (left >= lower && left <= upper && top >= lower && top <= upper &&
            width > 0 && width <= upper && height > 0 && height <= upper &&
            left + width <= upper && top + height <= upper) {
          // rcNormalPosition uses workspace coordinates for this window.
          // Restore through SetWindowPlacement, then clamp in screen coordinates.
          WINDOWPLACEMENT placement{sizeof(placement)};
          placement.showCmd = SW_HIDE;
          placement.rcNormalPosition = {static_cast<LONG>(left), static_cast<LONG>(top),
                                        static_cast<LONG>(left + width), static_cast<LONG>(top + height)};
          RECT screen_bounds{};
          if (SetWindowPlacement(window, &placement) && GetWindowRect(window, &screen_bounds)) {
            restored_screen_bounds = screen_bounds;
          }
        }
      }
    } catch (...) {}
  }
  MONITORINFO monitor{sizeof(monitor)};
  if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) return;
  const int work_left = static_cast<int>(monitor.rcWork.left);
  const int work_top = static_cast<int>(monitor.rcWork.top);
  const int work_w = static_cast<int>(monitor.rcWork.right - monitor.rcWork.left);
  const int work_h = static_cast<int>(monitor.rcWork.bottom - monitor.rcWork.top);
  if (!restored_screen_bounds) {
    const int w = std::min(1792, work_w);
    const int h = std::min(1024, work_h);
    const int x = work_left + std::max(0, (work_w - w) / 2);
    const int y = work_top + std::max(0, (work_h - h) / 2);
    SetWindowPos(window, nullptr, x, y, w, h, SWP_NOACTIVATE | SWP_NOZORDER);
    return;
  }
  const auto& bounds = *restored_screen_bounds;
  const int width = std::min(std::max(980, static_cast<int>(bounds.right - bounds.left)), work_w);
  const int height = std::min(std::max(760, static_cast<int>(bounds.bottom - bounds.top)), work_h);
  const int left = std::clamp(static_cast<int>(bounds.left), work_left, work_left + work_w - width);
  const int top = std::clamp(static_cast<int>(bounds.top), work_top, work_top + work_h - height);
  SetWindowPos(window, nullptr, left, top, width, height,
               SWP_NOACTIVATE | SWP_NOZORDER);
}

std::wstring queue_summary(const std::filesystem::path& path,
                           const hdrbridge::SourceInfo& info) {
  std::wostringstream out;
  out << path.filename().wstring() << L"    " << widen(info.format)
      << L" · " << info.width << L"×" << info.height
      << L" · " << info.bit_depth << L"-bit";
  if (info.transfer == 16) out << L" PQ";
  else if (info.transfer == 18) out << L" HLG";
  if (info.gain_map_present) out << L" · Gain Map";
  return out.str();
}

LRESULT CALLBACK button_feedback(HWND control, UINT message, WPARAM wparam,
                                 LPARAM lparam, UINT_PTR id, DWORD_PTR level) {
  constexpr UINT_PTR timer = 0x4842;
  const bool hot = GetPropW(control, L"HBHot") != nullptr;
  if ((message == WM_MOUSEMOVE && !hot) || (message == WM_MOUSELEAVE && hot)) {
    if (!hot) {
      TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, control, 0};
      if (TrackMouseEvent(&track)) SetPropW(control, L"HBHot", reinterpret_cast<HANDLE>(1));
    } else RemovePropW(control, L"HBHot");
    BOOL animate = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
    if (!animate || !SetTimer(control, timer, 15, nullptr)) {
      SetWindowSubclass(control, button_feedback, id, hot ? 0 : 100);
      InvalidateRect(control, nullptr, FALSE);
    }
  } else if (message == WM_TIMER && wparam == timer) {
    const int next = std::clamp(static_cast<int>(level) + (hot ? 18 : -15), 0, 100);
    SetWindowSubclass(control, button_feedback, id, next);
    if (next == 0 || next == 100) KillTimer(control, timer);
    InvalidateRect(control, nullptr, FALSE);
    return 0;
  } else if (message == WM_NCDESTROY) {
    KillTimer(control, timer);
    RemovePropW(control, L"HBHot");
    RemoveWindowSubclass(control, button_feedback, id);
  }
  return DefSubclassProc(control, message, wparam, lparam);
}

void paint_button(AppState* s, const NMCUSTOMDRAW& nm) {
  HWND button = nm.hdr.hwndFrom;
  const bool dark = s->dark;
  const bool disabled = (nm.uItemState & CDIS_DISABLED) || !IsWindowEnabled(button);
  const bool pressed = !disabled && (nm.uItemState & CDIS_SELECTED);
  DWORD_PTR level = 0;
  GetWindowSubclass(button, button_feedback, 1, &level);
  const int hover = disabled ? 0 : static_cast<int>(level);
  const COLORREF red = dark ? RGB(255, 153, 148) : RGB(179, 38, 42);
  COLORREF fg = s->text_color;
  COLORREF fill = dark ? RGB(44, 48, 55) : s->surface_color;
  COLORREF edge = outline(dark);
  if (disabled) {
    fill = tint(s->background_color, fill, 45);
    fg = s->muted_text_color;
    edge = tint(s->background_color, edge, 60);
  } else {
    if (s->settings_window && GetDlgCtrlID(button) == IDOK) {
      fill = edge = dark ? RGB(164, 204, 255) : RGB(29, 93, 161);
      fg = dark ? RGB(12, 43, 76) : RGB(255, 255, 255);
    } else if (GetPropW(button, L"SettingsLink")) {
      fill = edge = s->background_color;
      fg = dark ? RGB(164, 204, 255) : RGB(29, 93, 161);
    } else if (button == s->cancel_button && s->running) {
      fill = dark ? RGB(88, 47, 50) : RGB(255, 229, 227);
      edge = dark ? RGB(113, 62, 64) : RGB(244, 200, 197);
      fg = red;
    } else if (button == s->cancel_button || (button == s->preview_toggle && s->preview_enabled)) {
      fill = dark ? RGB(41, 67, 95) : RGB(218, 235, 254);
      edge = dark ? RGB(55, 85, 117) : RGB(191, 216, 246);
      fg = dark ? RGB(190, 222, 255) : RGB(11, 73, 137);
    } else if (button == s->remove_all_tasks) {
      const int amount = pressed ? 100 : hover;
      fg = tint(fg, red, amount);
      fill = tint(fill, dark ? RGB(88, 47, 50) : RGB(255, 229, 227), amount);
      edge = tint(edge, red, amount / 3);
    } else if (button == s->remove || button == s->clear) fg = tint(fg, red, hover);
    else if (button == s->activity_toggle) {
      fill = edge = s->background_color;
    } else if (button == s->reset_layout || button == s->reset_settings || button == s->preview_toggle) {
      edge = tint(edge, s->text_color, 13);
      if (dark) fill = RGB(48, 53, 61);
    }
    const int strength = pressed ? 15 : button == s->remove_all_tasks ? 0
        : MulDiv(hover, dark ? 9 : 6, 100);
    fill = tint(fill, s->text_color, strength);
    edge = tint(edge, s->text_color, strength);
  }
  FillRect(nm.hdc, &nm.rc, s->background_brush);
  if ((nm.uItemState & CDIS_FOCUS) &&
      !(SendMessageW(s->window, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) edge = outline(dark, true);
  rounded_box(nm.hdc, nm.rc, fill, edge, 4);
  if (button == s->activity_toggle) {
    RECT icon = nm.rc;
    icon.right = icon.left + 26;
    hdrbridge::desktop::icons::draw_lucide_chevron(nm.hdc, icon, fg, 1, 96,
                                                   static_cast<float>(s->activity_angle));
    RECT text = nm.rc;
    text.left = icon.right;
    SetTextColor(nm.hdc, fg);
    draw_mixed_text(nm.hdc, s->font, s->cjk_font, control_text(button), text, DT_LEFT | DT_VCENTER);
  } else {
    SetTextColor(nm.hdc, fg);
    draw_mixed_text(nm.hdc, s->font, s->cjk_font, control_text(button), nm.rc,
                    DT_CENTER | DT_VCENTER);
  }
}

int rich_frame_radius(HWND control) {
  return (GetWindowLongPtrW(control, GWL_STYLE) & ES_MULTILINE) ? 6 : 5;
}

// Keep vertical padding outside the RichEdit client so scrolling cannot copy text into it.
int rich_vertical_inset(HWND control) {
  return (GetWindowLongPtrW(control, GWL_STYLE) & ES_MULTILINE)
      ? 1 + MulDiv(6, GetDpiForWindow(control), 96) : 1;
}

LRESULT CALLBACK panel_frame(HWND control, UINT message, WPARAM wparam,
                             LPARAM lparam, UINT_PTR, DWORD_PTR data) {
  const auto* s = reinterpret_cast<const AppState*>(data);
  const LRESULT result = DefSubclassProc(control, message, wparam, lparam);
  if (message == WM_NCDESTROY) {
    RemoveWindowSubclass(control, panel_frame, 1);
  } else if (message == WM_SETFOCUS || message == WM_KILLFOCUS) {
    RedrawWindow(control, nullptr, nullptr, RDW_FRAME | RDW_INVALIDATE);
  } else if (message == WM_NCPAINT) {
    RECT bounds{};
    GetWindowRect(control, &bounds);
    OffsetRect(&bounds, -bounds.left, -bounds.top);
    HDC dc = GetWindowDC(control);
    if (dc) {
      const int radius = rich_frame_radius(control);
      // Leave the client and native scrollbar untouched during frame painting.
      const int inset = rich_vertical_inset(control);
      ExcludeClipRect(dc, radius, inset, bounds.right - radius, bounds.bottom - inset);
      FillRect(dc, &bounds, s->background_brush);
      rounded_box(dc, bounds, s->surface_color, outline(s->dark, GetFocus() == control), radius);
      ReleaseDC(control, dc);
    }
  }
  return result;
}

LRESULT CALLBACK splitter_subclass(HWND control, UINT message, WPARAM wparam,
                                   LPARAM lparam, UINT_PTR, DWORD_PTR kind) {
  if (message == WM_SETCURSOR) {
    SetCursor(LoadCursorW(nullptr, (kind == 1 || kind == 4) ? IDC_SIZEWE : IDC_SIZENS));
    return TRUE;
  }
  if (message == WM_LBUTTONDOWN) {
    const bool vertical = kind == 1 || kind == 4;
    const int offset = vertical ? GET_X_LPARAM(lparam) : GET_Y_LPARAM(lparam);
    SetPropW(control, L"HBGrip", reinterpret_cast<HANDLE>(static_cast<INT_PTR>(offset + 1)));
    SetCapture(control);
    return 0;
  }
  if (message == WM_CAPTURECHANGED) RemovePropW(control, L"HBGrip");
  if (message == WM_MOUSEMOVE && GetCapture() == control) {
    POINT point{};
    GetCursorPos(&point);
    ScreenToClient(GetParent(control), &point);
    const int offset = static_cast<int>(reinterpret_cast<INT_PTR>(GetPropW(control, L"HBGrip"))) - 1;
    if (kind == 1 || kind == 4) point.x -= offset;
    else point.y -= offset;
    SendMessageW(GetParent(control), WM_APP_SPLITTER_MOVE,
                 static_cast<WPARAM>(kind), MAKELPARAM(point.x, point.y));
    return 0;
  }
  if (message == WM_LBUTTONUP && GetCapture() == control) {
    ReleaseCapture();
    SendMessageW(GetParent(control), WM_APP_SPLITTER_END,
                 static_cast<WPARAM>(kind), 0);
    return 0;
  }
  return DefSubclassProc(control, message, wparam, lparam);
}

LRESULT CALLBACK mixed_static_subclass(HWND control, UINT message, WPARAM wparam,
                                       LPARAM lparam, UINT_PTR, DWORD_PTR data) {
  auto* state = reinterpret_cast<AppState*>(data);
  if (message == WM_SETTEXT) {
    const LRESULT result = DefSubclassProc(control, message, wparam, lparam);
    InvalidateRect(control, nullptr, TRUE);
    return result;
  }
  if (message == WM_ERASEBKGND) {
    return 1;
  }
  if (message == WM_PAINT && state && state->font) {
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(control, &ps);
    RECT rc{};
    GetClientRect(control, &rc);
    HBRUSH bg = reinterpret_cast<HBRUSH>(SendMessageW(
        GetParent(control), WM_CTLCOLORSTATIC,
        reinterpret_cast<WPARAM>(dc), reinterpret_cast<LPARAM>(control)));
    FillRect(dc, &rc, bg ? bg : state->background_brush);
    const int len = GetWindowTextLengthW(control);
    if (len > 0) {
      std::wstring text(static_cast<size_t>(len) + 1u, L'\0');
      GetWindowTextW(control, text.data(), len + 1);
      text.resize(static_cast<size_t>(len));
      const LONG_PTR style = GetWindowLongPtrW(control, GWL_STYLE);
      const LONG_PTR align = style & SS_TYPEMASK;
      UINT flags = ((control == state->status || (style & SS_CENTERIMAGE)) ? DT_VCENTER : DT_TOP) | (align == SS_CENTER ? DT_CENTER :
                             align == SS_RIGHT ? DT_RIGHT : DT_LEFT);
      if ((style & SS_PATHELLIPSIS) == SS_PATHELLIPSIS) flags |= DT_PATH_ELLIPSIS;
      else if ((style & SS_ENDELLIPSIS) == SS_ENDELLIPSIS) flags |= DT_END_ELLIPSIS;
      HFONT primary = control == state->title ? state->title_font :
                      control == state->version ? state->version_font : state->font;
      if (GetPropW(control, L"HBMuted")) SetTextColor(dc, state->muted_text_color);
      draw_mixed_text(dc, primary, state->cjk_font, text, rc, flags);
    }
    EndPaint(control, &ps);
    return 0;
  }
  return DefSubclassProc(control, message, wparam, lparam);
}

void combo_notification(WPARAM wp, LPARAM lp) {
  auto combo = reinterpret_cast<HWND>(lp);
  if (!combo) return;
  if (HIWORD(wp) == CBN_DROPDOWN) {
    // The list is positioned by Win32 after the parent receives CBN_DROPDOWN.
    PostMessageW(combo, WM_APP_CENTER_COMBO, 0, 0);
  } else if (HIWORD(wp) == CBN_CLOSEUP || HIWORD(wp) == CBN_SELCHANGE) {
    InvalidateRect(combo, nullptr, FALSE);
  }
}

LRESULT CALLBACK combo_mixed_subclass(HWND control, UINT message, WPARAM wparam,
                                        LPARAM lparam, UINT_PTR, DWORD_PTR data) {
  auto* state = reinterpret_cast<AppState*>(data);
  if (message == WM_APP_CENTER_COMBO) {
    COMBOBOXINFO info{sizeof(info)};
    if (GetComboBoxInfo(control, &info) && IsWindowVisible(info.hwndList)) {
      RECT list{};
      GetClientRect(info.hwndList, &list);
      const int height = static_cast<int>(SendMessageW(control, CB_GETITEMHEIGHT, 0, 0));
      const int count = static_cast<int>(SendMessageW(control, CB_GETCOUNT, 0, 0));
      const int index = static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0));
      const int rows = height > 0 ? list.bottom / height : 0;
      if (index >= 0 && rows > 0 && count > rows)
        SendMessageW(control, CB_SETTOPINDEX, std::clamp(index - rows / 2, 0, count - rows), 0);
    }
    InvalidateRect(control, nullptr, FALSE);
    return 0;
  }
  if (message == WM_SETFOCUS || message == WM_KILLFOCUS || message == WM_KEYDOWN ||
      message == WM_LBUTTONDOWN) {
    if (message == WM_KEYDOWN || (message == WM_SETFOCUS && !(GetKeyState(VK_LBUTTON) & 0x8000)))
      SetPropW(control, L"HBKeyboard", reinterpret_cast<HANDLE>(1));
    else
      RemovePropW(control, L"HBKeyboard");
    InvalidateRect(control, nullptr, FALSE);
  }
  if (message == WM_MOUSEMOVE) {
    if (!GetPropW(control, L"HBHot")) {
      SetPropW(control, L"HBHot", reinterpret_cast<HANDLE>(1));
      TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, control, 0};
      TrackMouseEvent(&tme);
      InvalidateRect(control, nullptr, FALSE);
    }
  } else if (message == WM_MOUSELEAVE) {
    RemovePropW(control, L"HBHot");
    InvalidateRect(control, nullptr, FALSE);
  } else if (message == WM_ERASEBKGND) {
    return 1;
  } else if (message == WM_PAINT && state && state->font) {
    PAINTSTRUCT ps{};
    HDC target = BeginPaint(control, &ps);
    RECT rc{};
    GetClientRect(control, &rc);
    HDC buffer = CreateCompatibleDC(target);
    HBITMAP bitmap = buffer ? CreateCompatibleBitmap(target, rc.right, rc.bottom) : nullptr;
    HGDIOBJ previous = bitmap ? SelectObject(buffer, bitmap) : nullptr;
    HDC dc = previous ? buffer : target;
    const bool disabled = !IsWindowEnabled(control);
    const UINT dpi = GetDpiForWindow(control);
    const int btn_w = MulDiv(22, dpi, 96);
    draw_combo_chrome(dc, control, rc, state->dark, state->surface_color,
                      state->background_color, state->text_color,
                      state->muted_text_color, btn_w);
    const int sel = static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0));
    if (sel >= 0) {
      const int len = static_cast<int>(SendMessageW(control, CB_GETLBTEXTLEN, sel, 0));
      if (len > 0) {
        std::wstring text(static_cast<size_t>(len) + 1u, L'\0');
        const int copied = static_cast<int>(SendMessageW(
            control, CB_GETLBTEXT, sel, reinterpret_cast<LPARAM>(text.data())));
        if (copied > 0) {
          text.resize(static_cast<size_t>(copied));
          RECT tr = rc;
          tr.left += MulDiv(8, dpi, 96);
          tr.right = std::max<LONG>(tr.left, rc.right - btn_w - MulDiv(2, dpi, 96));
          SetTextColor(dc, disabled ? state->muted_text_color : state->text_color);
          draw_mixed_text(dc, state->font, state->cjk_font, text, tr,
                          DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
        }
      }
    }
    if (previous) {
      BitBlt(target, 0, 0, rc.right, rc.bottom, buffer, 0, 0, SRCCOPY);
      SelectObject(buffer, previous);
    }
    if (bitmap) DeleteObject(bitmap);
    if (buffer) DeleteDC(buffer);
    EndPaint(control, &ps);
    return 0;
  } else if (message == WM_NCDESTROY) {
    RemovePropW(control, L"HBKeyboard");
    RemovePropW(control, L"HBHot");
  }
  return DefSubclassProc(control, message, wparam, lparam);
}

// On focus changes Win32 fills the selection field before WM_DRAWITEM.
// Keep the previous frame intact until the buffered WM_PAINT replaces it.
bool buffered_combo_field(LPARAM control) {
  DWORD_PTR data{};
  return GetWindowSubclass(reinterpret_cast<HWND>(control), combo_mixed_subclass, 1, &data) != FALSE;
}

void update_rich_insets(HWND control) {
  if (!control) return;
  const UINT dpi = GetDpiForWindow(control);
  const LONG_PTR style = GetWindowLongPtrW(control, GWL_STYLE);
  if ((style & ES_MULTILINE) != 0) {
    RECT rc{};
    GetClientRect(control, &rc);
    InflateRect(&rc, rich_frame_radius(control) - 1 - MulDiv(8, dpi, 96), 0);
    SendMessageW(control, EM_SETRECT, 0, reinterpret_cast<LPARAM>(&rc));
  } else {
    SendMessageW(control, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
                 MAKELPARAM(MulDiv(6, dpi, 96) - 4, MulDiv(6, dpi, 96) - 4));
  }
}

LRESULT CALLBACK rich_edit_subclass(HWND control, UINT message, WPARAM wparam,
                                    LPARAM lparam, UINT_PTR, DWORD_PTR data) {
  auto* state = reinterpret_cast<AppState*>(data);
  if (message == WM_NCCALCSIZE) {
    const LRESULT res = DefSubclassProc(control, message, wparam, lparam);
    if (lparam) {
      RECT* client = wparam ? &reinterpret_cast<NCCALCSIZE_PARAMS*>(lparam)->rgrc[0]
                            : reinterpret_cast<RECT*>(lparam);
      InflateRect(client, -rich_frame_radius(control), -rich_vertical_inset(control));
    }
    return res;
  }
  if (message == WM_SIZE) {
    const LRESULT res = DefSubclassProc(control, message, wparam, lparam);
    update_rich_insets(control);
    return res;
  }
  if (message == WM_PAINT && state && state->font &&
      control == state->base_name &&
      GetWindowTextLengthW(control) == 0 && !state->base_name_cue.empty()) {
    const LRESULT result = DefSubclassProc(control, message, wparam, lparam);
    RECT rc{};
    GetClientRect(control, &rc);
    const UINT dpi = GetDpiForWindow(control);
    rc.left += MulDiv(6, dpi, 96) - 4;
    rc.right -= MulDiv(6, dpi, 96) - 4;
    HDC dc = GetDC(control);
    if (dc) {
      SetTextColor(dc, state->muted_text_color);
      draw_mixed_text(dc, state->font, state->cjk_font,
                      ui::render(state->base_name_cue), rc,
                      DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
      ReleaseDC(control, dc);
    }
    return result;
  }
  if (message == WM_PASTE && state &&
      (control == state->base_name || control == state->name_suffix)) {
    if (OpenClipboard(control)) {
      std::wstring plain;
      if (HANDLE handle = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* ptr = static_cast<const wchar_t*>(GlobalLock(handle))) {
          plain = ptr;
          GlobalUnlock(handle);
        }
      }
      CloseClipboard();
      plain.erase(std::remove_if(plain.begin(), plain.end(), [](wchar_t ch) {
        return ch == L'\r' || ch == L'\n';
      }), plain.end());
      if (!plain.empty()) {
        HDC dc = GetDC(control);
        const auto runs = split_font_runs(dc, state->font, plain);
        if (dc) ReleaseDC(control, dc);
        const wchar_t* eng_family = ui_english_font_family();
        const wchar_t* cjk_family = ui_cjk_font_family();
        for (const auto& run : runs) {
          set_rich_selection_format(control, run.use_cjk ? cjk_family : eng_family,
                                    state->text_color);
          std::wstring chunk(run.text);
          SendMessageW(control, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(chunk.c_str()));
        }
      }
    }
    return 0;
  }
  if (message == WM_CHAR && wparam == L'\r' &&
      (GetWindowLongPtrW(control, GWL_STYLE) & ES_MULTILINE) == 0) {
    return 0;
  }
  if (control == state->base_name &&
      (message == WM_SETFOCUS || message == WM_KILLFOCUS || message == WM_CHAR ||
       message == WM_SETTEXT || message == EM_REPLACESEL)) {
    const LRESULT result = DefSubclassProc(control, message, wparam, lparam);
    InvalidateRect(control, nullptr, TRUE);
    return result;
  }
  return DefSubclassProc(control, message, wparam, lparam);
}

void refresh_inspector(AppState* state) {
  set_rich_text_mixed(state->inspector, ui::render(state->inspector_text),
                      state->font, state->text_color, true);
}

void set_inspector_text(AppState* state, const std::wstring& canonical,
                        bool scroll_top = true) {
  state->inspector_text = canonical;
  set_rich_text_mixed(state->inspector, ui::render(canonical),
                      state->font, state->text_color, !scroll_top);
}

void set_base_name_cue(AppState* state, const std::wstring& canonical) {
  state->base_name_cue = canonical;
  if (state->base_name) InvalidateRect(state->base_name, nullptr, TRUE);
}

void set_rich_editable_text(AppState* state, HWND rich, const std::wstring& text) {
  set_rich_text_mixed(rich, text, state->font, state->text_color, false);
}

void refresh_activity(AppState* state) {
  set_rich_text_mixed(state->log, ui::render(state->activity_text),
                      state->font, state->text_color, true);
}

void append_log(AppState* state, const std::wstring& line) {
  const int length = GetWindowTextLengthW(state->log);
  const std::wstring canonical = (length > 0 ? L"\r\n" : L"") + line;
  state->activity_text += canonical;
  append_rich_mixed(state->log, ui::render(canonical), state->font, state->text_color);
  SendMessageW(state->log, EM_SCROLLCARET, 0, 0);
}

std::wstring metadata_status_label(const std::string& status) {
  if (status == "present") return HB_UI("Present");
  if (status == "absent") return HB_UI("Absent");
  if (status == "read-error") return HB_UI("Read error");
  return HB_UI("Unsupported");
}

std::wstring primaries_label(uint16_t value) {
  if (value == 9) return L"BT.2020";
  if (value == 12) return L"Display P3 / P3-D65";
  if (value == 1) return HB_UI("BT.709 / sRGB primaries");
  return HB_UI("Unspecified / other primaries");
}

std::wstring transfer_label(uint16_t value) {
  if (value == 1) return L"BT.709";
  if (value == 16) return L"PQ / ST 2084";
  if (value == 18) return L"HLG / BT.2100";
  if (value == 13) return HB_UI("sRGB transfer");
  if (value == 14) return L"BT.2020 SDR";
  if (value == 8) return HB_UI("Linear");
  return HB_UI("Unspecified / other transfer");
}

std::wstring matrix_label(uint16_t value) {
  if (value == 0) return HB_UI("RGB / identity");
  if (value == 9) return HB_UI("BT.2020 non-constant luminance");
  return HB_UI("Matrix ") + std::to_wstring(value);
}

std::wstring source_summary(const hdrbridge::SourceInfo& i) {
  std::wostringstream out;
  out << HB_UI("IMAGE\r\n") << i.width << L" × " << i.height
      << L"\r\n" << widen(i.format) << L"  •  " << widen(i.asset_kind)
      << HB_UI("\r\n\r\nCONTAINER\r\n") << widen(i.container_brand)
      << L"\r\n" << widen(i.codec);

  if (!i.interpretation.empty()) out << HB_UI("\r\nInterpretation  ") << widen(i.interpretation);
  if (i.gain_map_present) {
    out << HB_UI("\r\n\r\nBASE RENDITION\r\n")
        << i.base_width << L" × " << i.base_height << L"  •  "
        << i.base_bit_depth << L"-bit  •  " << widen(i.base_codec)
        << L"  •  " << i.base_channels << HB_UI(" channels")
        << L"\r\n" << widen(i.base_color_space) << L"  •  "
        << widen(i.base_transfer) << L"  •  "
        << (!i.range_known ? HB_UI("Unknown range") : i.full_range ? HB_UI("Full range") : HB_UI("Limited range"))
        << HB_UI("\r\nSource color  ") << primaries_label(i.primaries)
        << L"  •  " << transfer_label(i.transfer)
        << L"  •  " << matrix_label(i.matrix)
        << HB_UI("\r\n\r\nGAIN MAP\r\nFamily  ") << widen(i.gain_map_family)
        << HB_UI("\r\nMap  ") << i.gain_map_width << L" × " << i.gain_map_height
        << L"  •  " << (i.gain_map_channels == 3 ? HB_UI("RGB (3 channels)") :
                          i.gain_map_channels == 1 ? HB_UI("Mono (1 channel)") : HB_UI("Unknown channels"))
        << HB_UI("\r\nScale  ") << i.gain_map_scale_x << L"× × "
        << i.gain_map_scale_y << L"×"
        << HB_UI("\r\nCapacity  ") << i.hdr_capacity_min << L" – "
        << i.hdr_capacity_max << L"×  (log2 " << i.base_hdr_headroom
        << L" – " << i.alternate_hdr_headroom << L")"
        << HB_UI("\r\nGain min/max  R ") << i.gain_map_min[0] << L" / " << i.gain_map_max[0]
        << L"  G " << i.gain_map_min[1] << L" / " << i.gain_map_max[1]
        << L"  B " << i.gain_map_min[2] << L" / " << i.gain_map_max[2]
        << HB_UI("\r\nGamma  ") << i.gain_map_gamma[0] << L" / "
        << i.gain_map_gamma[1] << L" / " << i.gain_map_gamma[2];
    if (i.base_item_id || i.gain_map_item_id || i.tone_map_item_id) {
      out << HB_UI("\r\nItems  base ") << i.base_item_id << HB_UI(" / map ")
          << i.gain_map_item_id << L" / tmap " << i.tone_map_item_id;
    }
    if (!i.auxiliary_type.empty()) {
      out << HB_UI("\r\nAuxiliary type  ") << widen(i.auxiliary_type);
    }
    out << HB_UI("\r\n\r\nRECONSTRUCTED HDR\r\n")
        << i.width << L" × " << i.height << L"  •  "
        << widen(i.reconstructed_color_space) << L"  •  "
        << widen(i.reconstructed_transfer) << L"  •  "
        << widen(i.reconstructed_precision);
  } else {
    out << HB_UI("\r\n\r\nPRIMARY ITEM\r\n");
    if (i.is_grid) {
      out << HB_UI("Grid ") << i.grid_columns << L" × " << i.grid_rows
          << HB_UI("\r\nTile ") << i.tile_width << L" × " << i.tile_height;
    } else {
      out << HB_UI("Single image");
    }
    const std::string depth_prefix = std::to_string(i.bit_depth) + "-bit ";
    out << HB_UI("\r\n\r\nSOURCE SIGNAL\r\n");
    if (i.pixel_format.rfind(depth_prefix, 0) != 0) {
      out << i.bit_depth << L"-bit  ";
    }
    out << widen(i.pixel_format) << L"  •  "
        << (!i.range_known ? HB_UI("Unknown range") : i.full_range ? HB_UI("Full range") : HB_UI("Limited range"));
    if (!i.color_model.empty() || i.is_float || i.has_alpha) {
      out << L"\r\n";
      bool need_sep = false;
      auto append_part = [&](const std::wstring& part) {
        if (need_sep) out << L"  •  ";
        out << part;
        need_sep = true;
      };
      if (!i.color_model.empty()) append_part(widen(i.color_model));
      if (i.is_float) append_part(HB_UI("Float"));
      if (i.has_alpha) append_part(HB_UI("Alpha"));
    }
    out << HB_UI("\r\n\r\nNATIVE SIGNAL\r\n");
    if (i.native_color_present) {
      out << widen(i.native_color_description) << L"  " << i.native_primaries
          << L" / " << i.native_transfer << L" / " << i.native_matrix
          << L"\r\n" << primaries_label(i.native_primaries) << L" / "
          << transfer_label(i.native_transfer);
    } else {
      out << HB_UI("CICP/NCLX: Absent / Unspecified");
    }
    out << HB_UI("\r\n\r\nICC SIGNAL\r\n");
    if (i.icc_present) {
      out << HB_UI("Present\r\nProfile  ")
          << (i.icc_description.empty() ? HB_UI("Unreadable / unnamed") : widen(i.icc_description));
      if (!i.icc_version.empty()) out << HB_UI("\r\nICC version  ") << widen(i.icc_version);
      if (i.icc_cicp_present) {
        out << L"\r\nICC CICP  " << i.icc_primaries << L" / " << i.icc_transfer
            << L" / " << i.icc_matrix << L" / " << (i.icc_full_range ? 1 : 0)
            << L"\r\n" << primaries_label(i.icc_primaries) << L" / "
            << transfer_label(i.icc_transfer);
      } else {
        out << HB_UI("\r\nICC CICP  Absent");
        if (i.icc_transfer != 0 || i.icc_primaries != 0) {
          out << HB_UI("\r\nICC transform  ") << primaries_label(i.icc_primaries)
              << L" / " << transfer_label(i.icc_transfer);
        }
      }
      if (!i.icc_transfer_interpretation.empty()) {
        out << HB_UI("\r\nInterpretation  ") << widen(i.icc_transfer_interpretation);
      }
    } else {
      out << HB_UI("Absent");
    }
    out << HB_UI("\r\n\r\nRESOLVED COLOR\r\n")
        << primaries_label(i.primaries) << L" / " << transfer_label(i.transfer)
        << HB_UI("\r\nHDR signaling  ") << widen(i.resolved_signaling_source)
        << (i.color_signaling_conflict ? HB_UI(" — Color signaling conflict") : L"")
        << HB_UI("\r\nRepresentation  ") << widen(i.asset_kind)
        << HB_UI("\r\nPrimaries  ") << primaries_label(i.primaries)
        << HB_UI("\r\nTransfer   ") << transfer_label(i.transfer)
        << HB_UI("\r\nMatrix     ") << matrix_label(i.matrix);
    if (i.asset_kind != "direct-hdr" && i.asset_kind != "gain-map-hdr") {
      out << HB_UI("\r\nReference white  203 nit (BT.2408)");
    }
  }
  if (!i.signal_warning.empty()) {
    out << HB_UI("\r\nWarning    ") << widen(i.signal_warning);
  }
  out << HB_UI("\r\n\r\nSOURCE METADATA\r\nEXIF  ") << metadata_status_label(i.exif_status)
      << L"\r\nXMP   " << metadata_status_label(i.xmp_status)
      << L"\r\nICC   " << metadata_status_label(i.icc_status)
      << HB_UI("\r\nOrientation  ") << metadata_status_label(i.orientation_status)
      << HB_UI("  •  source ") << static_cast<int>(i.original_orientation)
      << HB_UI(" -> canonical ") << static_cast<int>(
          i.orientation_normalized ? 1 : i.original_orientation);
  return out.str();
}

std::wstring mode_for_index(int index) {
  switch (index) {
    case 1: return L"png-pq16";
    case 2: return L"tiff-pq16";
    case 3: return L"jxl-pq16";
    case 4: return L"jxr-scrgb-fp16";
    case 5: return L"avif-pq10";
    case kHeif: return L"heif-pq10";
    case kExr: return L"exr";
    case 6: return L"gainmap-extract";
    default: return L"ultrahdr";
  }
}

int index_for_mode(const std::wstring& mode) {
  if (mode == L"png-pq16") return 1;
  if (mode == L"tiff-pq16") return 2;
  if (mode == L"jxl-pq16") return 3;
  if (mode == L"jxr-scrgb-fp16") return 4;
  if (mode == L"heif-pq10") return kHeif;
  if (mode == L"avif-pq10") return 5;
  if (mode == L"exr") return kExr;
  if (mode == L"gainmap-extract") return 6;
  return 0;
}

std::wstring format_label_for_mode(const std::wstring& mode) {
  if (mode == L"ultrahdr") return L"Ultra HDR JPEG";
  if (mode == L"png-pq16") return L"HDR PNG";
  if (mode == L"jxl-pq16") return L"JPEG XL";
  if (mode == L"jxr-scrgb-fp16") return L"JPEG XR FP16";
  if (mode == L"heif-pq10") return L"HDR HEIF";
  if (mode == L"avif-pq10") return L"HDR AVIF";
  if (mode == L"exr") return L"OpenEXR";
  if (mode == L"tiff-pq16") return L"HDR TIFF";
  return HB_UI("Gain Map");
}

std::wstring source_format_label(const std::filesystem::path& path) {
  std::wstring extension = path.extension().wstring();
  if (!extension.empty() && extension.front() == L'.') extension.erase(extension.begin());
  std::transform(extension.begin(), extension.end(), extension.begin(), towupper);
  return extension.empty() ? HB_UI("Image") : extension;
}

std::wstring task_summary(const ConversionTask& task) {
  const wchar_t* marker = HB_UI("Pending");
  if (task.status == QueueStatus::running) marker = HB_UI("PROCESSING");
  else if (task.status == QueueStatus::success) marker = HB_UI("Complete");
  else if (task.status == QueueStatus::skipped) marker = HB_UI("Skipped");
  else if (task.status == QueueStatus::failed) marker = HB_UI("Failed");
  std::wstring output_label = format_label_for_mode(task.options.mode);
  if (task.options.conversion.output_representation == "gainmap" &&
      (task.options.mode == L"jxl-pq16" || task.options.mode == L"avif-pq10" || task.options.mode == L"heif-pq10")) {
    output_label += HB_UI(" (Gain Map)");
  }
  if (task.options.conversion.photo_frame) {
    output_label += L" + ";
    output_label += HB_UI("Photo Frame");
  }
  if (task.options.conversion.luma_mode == "nits") {
    output_label += L" · " + std::to_wstring(static_cast<int>(
        std::llround(task.options.conversion.luma_target_nits))) + L"nit";
  } else if (task.options.conversion.luma_mode == "mult") {
    wchar_t mbuf[32]{};
    swprintf_s(mbuf, L" · %.2f×", task.options.conversion.luma_multiplier);
    output_label += mbuf;
  }
  return source_format_label(task.source) + L" → " + output_label +
      L"    " + marker + L"\r\n" +
      task.output.wstring();
}

void sync_task_list(AppState* state) {
  state->tasks_view.set_count(state->conversion_tasks.size());
}

std::wstring control_text(HWND control) {
  const int length = GetWindowTextLengthW(control);
  std::wstring value(static_cast<size_t>(length) + 1u, L'\0');
  if (length) GetWindowTextW(control, value.data(), length + 1);
  value.resize(static_cast<size_t>(length));
  return value;
}

void request_preview(AppState* state, const std::filesystem::path& path);

void cancel_preview(AppState* state) {
  if (state->preview_cancel) state->preview_cancel->store(true);
  state->preview_worker.cancel_all();
}

void clear_preview(AppState* state) {
  cancel_preview(state);
  ++state->preview_generation;
  state->preview_source.clear();
  if (state->edit_workbench) {
    if (state->inputs.empty()) state->edit_workbench->release_scope();
    state->edit_workbench->clear_image();
  }
}

std::wstring cached_gainmap_export_extension(const AppState* state,
                                             const std::filesystem::path& source) {
  const auto found = std::find(state->inputs.begin(), state->inputs.end(), source);
  const auto index = static_cast<size_t>(found - state->inputs.begin());
  if (index < state->input_infos.size() && state->input_infos[index]) {
    return widen(state->input_infos[index]->info.gain_map_default_export_extension);
  }
  return {};
}

void update_output_preview(AppState* state) {
  const bool editing_task = state->editing_task >= 0 &&
      static_cast<size_t>(state->editing_task) < state->conversion_tasks.size();
  const auto& preview_source = editing_task
      ? state->conversion_tasks[static_cast<size_t>(state->editing_task)].source
      : state->input;
  if (preview_source.empty()) return;
  try {
    hdrbridge::desktop::NamingRequest request;
    request.source = preview_source;
    request.gainmap_default_export_extension = cached_gainmap_export_extension(state, preview_source);
    request.selected_folder = state->selected_folder;
    request.use_source_folder = state->use_source_folder;
    const auto entered_base = control_text(state->base_name);
    request.base_name = (!editing_task && state->inputs.size() > 1u)
        ? preview_source.stem().wstring()
        : (entered_base.empty() ? preview_source.stem().wstring() : entered_base);
    request.suffix = SendMessageW(state->use_suffix, BM_GETCHECK, 0, 0) == BST_CHECKED
        ? control_text(state->name_suffix) : L"";
    const int format_index = selected_format(state->format);
    request.mode = mode_for_index(format_index);
    request.gainmap = SendMessageW(state->transfer, CB_GETCURSEL, 0, 0) == 2;
    const int gainmap_format = static_cast<int>(SendMessageW(
        state->gainmap_export_format, CB_GETCURSEL, 0, 0));
    request.gainmap_export_format = gainmap_format == 1 ? L"png" :
        gainmap_format == 2 ? L"tiff" : gainmap_format == 3 ? L"jpeg" : L"original";
    request.collision = SendMessageW(state->collision, CB_GETCURSEL, 0, 0) == 1
        ? hdrbridge::desktop::CollisionPolicy::overwrite
        : hdrbridge::desktop::CollisionPolicy::auto_number;
    state->output = hdrbridge::desktop::resolve_output_path(request);
    ui::set_text(state->output_path, state->output.c_str());
  } catch (const std::exception& error) {
    ui::set_text(state->output_path, ui::mark_known(widen(error.what())).c_str());
  }
}

void update_luma_summary(AppState* state) {
  if (!state || !state->luma_summary) return;
  if (state->active_format == 6) {
    ui::set_text(state->luma_summary, HB_UI("Extract Gain Map"));
    return;
  }
  std::wstring text = HB_UI("Luminance: ");
  if (state->luma_mode == "identity" ||
      (state->luma_mode == "mult" && std::abs(state->luma_multiplier - 1.0) <= 0.005 &&
       state->luma_color_boost <= 0.0)) {
    text += HB_UI("Original (1.00×)");
  } else {
    if (state->luma_mode == "nits") {
      text += std::to_wstring(static_cast<int>(std::llround(state->luma_target_nits))) + L" nit";
    } else {
      wchar_t mbuf[32]{};
      swprintf_s(mbuf, L"%.2f×", state->luma_multiplier);
      text += mbuf;
    }
    wchar_t bbuf[64]{};
    swprintf_s(bbuf, L" · %.2f · %d%%", state->luma_midtone_follow,
               static_cast<int>(std::llround(state->luma_color_boost * 100.0)));
    text += bbuf;
  }
  ui::set_text(state->luma_summary, text.c_str());
}

void frame_config(AppState* s,const std::filesystem::path& path,hdrbridge::ConversionOptions& o) {
  const bool editing=s->editing_task>=0;
  (editing?s->task_frame:s->frame_defaults).apply(o);
  o.frame_caption1.clear(); o.frame_caption2.clear();
  if(editing) {
    o.frame_caption1=s->task_text.camera; o.frame_caption2=s->task_text.parameters;
  } else if(auto it=s->captions.find(path);it!=s->captions.end()) {
    if(it->second.stamp!=source_stamp(path)) { s->captions.erase(it); return; }
    o.frame_caption1=it->second.camera; o.frame_caption2=it->second.parameters;
  }
}
void sync_frame(AppState* s) {
  hdrbridge::ConversionOptions o;
  frame_config(s,s->input,o);
  s->edit_workbench->frame_options(o);
}

TaskOptions capture_task_options(AppState* state) {
  TaskOptions captured;
  const int index = std::clamp(
      selected_format(state->format), 0, kHeif);
  const auto& opt = state->format_options[static_cast<size_t>(index)];
  captured.mode = mode_for_index(index);
  auto& options = captured.conversion;
  options.mode = narrow(captured.mode);
  frame_config(state,state->input,options);
  options.photo_frame = (index != 6) && state->photo_frame_enabled;
  options.luma_mode = index == 6 ? "identity" : state->luma_mode;
  options.luma_target_nits = state->luma_target_nits;
  options.luma_multiplier = state->luma_multiplier;
  options.luma_midtone_follow = state->luma_midtone_follow;
  options.luma_color_boost = state->luma_color_boost;
  options.lossless = is_effective_lossless(index, opt);
  captured.raw_exif = opt.exif;
  captured.raw_xmp = opt.xmp;
  options.copy_exif = index != 6 && !options.photo_frame && opt.exif;
  options.copy_xmp = index != 6 && !options.photo_frame && opt.xmp;
  const int quality = active_encoding_value(index, opt);
  options.image_quality = quality / 100.0f;
  options.base_quality = quality;
  options.gainmap_quality = quality;
  if (index == 1) options.png_compression_level = quality;
  if (index == kExr) {
    options.exr_compression_level = quality;
    options.exr_compressed = opt.compressed;
    options.exr_float = opt.transfer == 1;
  }
  if (index == 2) {
    options.tiff_compression_level = quality;
    options.tiff_compressed = opt.compressed;
  }
  constexpr int scales[] = {4, 2, 1};
  options.gainmap_scale = scales[std::clamp(opt.scale_index, 0, 2)];
  const bool non_jpeg_gainmap = (index == 3 || index == 5 || index == kHeif) && opt.transfer == 2;
  if (index == 5 || index == kHeif) {
    options.bit_depth = options.gainmap_bit_depth = opt.encoding().depth;
    options.chroma = opt.encoding().chroma;
  }
  options.multi_channel_gainmap = non_jpeg_gainmap || opt.channels == 1;
  options.output_gamut = active_gamut_for(index, opt);
  options.output_representation = non_jpeg_gainmap ? "gainmap" : "direct";
  options.output_transfer =
      (index == 1 || index == 3 || index == 5 || index == kHeif) &&
      opt.transfer == 1 ? "hlg" : "pq";
  options.overwrite = SendMessageW(state->collision, CB_GETCURSEL, 0, 0) == 1;
  options.gainmap_export_format = opt.extraction == 1 ? "png" :
      opt.extraction == 2 ? "tiff" : opt.extraction == 3 ? "jpeg" : "original";
  if (options.photo_frame) {
    wchar_t executable[MAX_PATH]{};
    GetModuleFileNameW(nullptr, executable, MAX_PATH);
    options.frame_font_path = narrow((std::filesystem::path(executable).parent_path() / L"assets" / L"fonts" / L"Roboto-Bold.ttf").wstring());
    options.frame_logo_path = narrow((std::filesystem::path(executable).parent_path() / L"assets" / L"frame-logos").wstring());
  }
  const bool editing_task = state->editing_task >= 0 &&
      static_cast<size_t>(state->editing_task) < state->conversion_tasks.size();
  captured.use_source_folder = state->use_source_folder;
  captured.selected_folder = state->selected_folder;
  captured.base_name = (!editing_task && state->inputs.size() > 1u)
      ? L"" : control_text(state->base_name);
  captured.suffix = control_text(state->name_suffix);
  captured.use_suffix = SendMessageW(state->use_suffix, BM_GETCHECK, 0, 0) == BST_CHECKED;
  captured.collision = options.overwrite ? hdrbridge::desktop::CollisionPolicy::overwrite
                                         : hdrbridge::desktop::CollisionPolicy::auto_number;
  return captured;
}

std::filesystem::path task_output_path(const std::filesystem::path& source,
                                       const TaskOptions& options,
                                       std::wstring gainmap_default_export_extension,
                                       std::filesystem::path* proposed = nullptr) {
  hdrbridge::desktop::NamingRequest request;
  request.source = source;
  request.gainmap_default_export_extension = std::move(gainmap_default_export_extension);
  request.selected_folder = options.selected_folder;
  request.use_source_folder = options.use_source_folder;
  request.base_name = options.base_name.empty() ? source.stem().wstring() : options.base_name;
  request.suffix = options.use_suffix ? options.suffix : L"";
  request.mode = options.mode;
  request.gainmap = options.conversion.output_representation == "gainmap";
  request.gainmap_export_format = widen(options.conversion.gainmap_export_format);
  request.collision = options.collision;
  return hdrbridge::desktop::resolve_output_path(request, proposed);
}

size_t selected_source_index(const AppState* state) {
  if (state->inputs.empty()) return 0;
  const int caret = state->files_view.caret();
  if (state->files_view.selected(caret)) return static_cast<size_t>(caret);
  const auto selected = state->files_view.selection();
  if (!selected.empty()) return static_cast<size_t>(selected.front());
  if (caret >= 0 && static_cast<size_t>(caret) < state->inputs.size()) {
    return static_cast<size_t>(caret);
  }
  return 0;
}

bool is_editing_task(const AppState* state) {
  return state->editing_task >= 0 &&
      static_cast<size_t>(state->editing_task) < state->conversion_tasks.size();
}

bool can_queue_or_update(const AppState* state) {
  if (state->running) return false;
  if (is_editing_task(state)) return true;
  if (state->inputs.empty()) return false;
  const auto selected = state->files_view.selection();
  if (!selected.empty()) {
    for (const int index : selected) {
      if (static_cast<size_t>(index) < state->inputs.size() &&
          (static_cast<size_t>(index) >= state->input_statuses.size() ||
           state->input_statuses[index].status != QueueStatus::failed)) return true;
    }
    return false;
  }
  return !state->input.empty();
}

void refresh_convert_button(AppState* state) {
  EnableWindow(state->convert, can_queue_or_update(state) ? TRUE : FALSE);
}

void refresh_current_source(AppState* state, bool force_preview = false);

void restore_queue_add_ui(AppState* state) {
  ui::set_text(state->convert, HB_UI("Add to queue"));
  if (state->inputs.empty()) {
    state->input.clear();
    state->output.clear();
    clear_preview(state);
    ui::set_text(state->source_path, HB_UI("Drop or add supported still images"));
    set_inspector_text(state, HB_UI("SOURCE INSPECTOR\r\n\r\nNo image selected"), true);
    ui::set_text(state->output_path, HB_UI("No output yet"));
    set_rich_editable_text(state, state->base_name, L"");
    set_base_name_cue(state, HB_UI("Base name"));
    refresh_convert_button(state);
    return;
  }
  const auto& selected_source = state->inputs[selected_source_index(state)];
  state->input = selected_source;
  sync_frame(state);
  const std::wstring source_text = selected_source.wstring();
  ui::send(state->source_path, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(source_text.c_str()));
  set_rich_editable_text(state, state->base_name,
                         state->inputs.size() > 1u ? std::wstring() : selected_source.stem().wstring());
  set_base_name_cue(state, state->inputs.size() > 1u ? HB_UI("Per-source base names")
                                                     : HB_UI("Base name"));
  if (state->use_source_folder) {
    ui::set_text(state->folder_path, selected_source.parent_path().c_str());
  } else if (!state->selected_folder.empty()) {
    ui::set_text(state->folder_path, state->selected_folder.c_str());
  }
  refresh_convert_button(state);
  update_output_preview(state);
  refresh_current_source(state);
}

void restore_main_options_after_edit(AppState* state) {
  if (!state->has_main_backup) return;
  state->format_options = state->backup_format_options;
  state->active_format = state->backup_active_format;
  state->use_suffix_enabled = state->backup_use_suffix;
  state->use_source_folder = state->backup_use_source_folder;
  state->selected_folder = state->backup_selected_folder;
  state->luma_mode = state->backup_luma_mode;
  state->luma_target_nits = state->backup_luma_target_nits;
  state->luma_multiplier = state->backup_luma_multiplier;
  state->luma_midtone_follow = state->backup_luma_midtone_follow;
  state->luma_color_boost = state->backup_luma_color_boost;
  state->photo_frame_enabled = state->backup_photo_frame_enabled;
  sync_frame(state);
  state->has_main_backup = false;
  state->last_encoding_format = -1;
  if (state->edit_workbench) {
    state->edit_workbench->set_params(
        state->luma_mode, state->luma_target_nits, state->luma_multiplier,
        state->luma_midtone_follow, state->luma_color_boost, state->photo_frame_enabled);
  }
  update_luma_summary(state);
  select_format(state->format, state->active_format);
  SendMessageW(state->source_folder, BM_SETCHECK,
               state->use_source_folder ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(state->collision, CB_SETCURSEL, std::clamp(state->backup_collision, 0, 1), 0);
  if (state->use_source_folder) {
    if (!state->inputs.empty()) {
      ui::set_text(state->folder_path,
                   state->inputs[selected_source_index(state)].parent_path().c_str());
    } else {
      ui::set_text(state->folder_path, HB_UI("Source folder"));
    }
  } else if (!state->selected_folder.empty()) {
    ui::set_text(state->folder_path, state->selected_folder.c_str());
  }
  update_mode_ui(state, false);
}

void cancel_task_edit(AppState* state) {
  if (state->editing_task >= 0 || state->has_main_backup) {
    state->editing_task = -1;
    restore_main_options_after_edit(state);
    restore_queue_add_ui(state);
  }
}

void add_or_update_task(AppState* state) {
  const bool editing = is_editing_task(state);
  if (!can_queue_or_update(state)) return;
  const auto first_new = state->conversion_tasks.size();
  try {
    auto options = capture_task_options(state);
    if (editing) {
      auto& existing = state->conversion_tasks[static_cast<size_t>(state->editing_task)];
      ConversionTask task;
      task.source = existing.source;
      task.options = options;
      task.output = task_output_path(task.source, task.options,
          cached_gainmap_export_extension(state, task.source), &task.output);
      task.status = QueueStatus::pending;
      existing = std::move(task);
      state->editing_task = -1;
      restore_main_options_after_edit(state);
      restore_queue_add_ui(state);
    } else {
      auto selected = state->files_view.selection();
      if (selected.empty()) {
        const auto found = std::find(state->inputs.begin(), state->inputs.end(), state->input);
        if (found != state->inputs.end()) selected.push_back(static_cast<int>(found - state->inputs.begin()));
      }
      if (!options.use_source_folder && options.selected_folder.empty())
        throw std::runtime_error("output folder is missing");
      if (options.use_suffix) hdrbridge::desktop::validate_output_suffix(options.suffix);
      std::vector<ConversionTask> batch;
      batch.reserve(selected.size());
      for (const int source_index : selected) {
        if (source_index < 0 || static_cast<size_t>(source_index) >= state->inputs.size()) continue;
        ConversionTask task;
        task.source = state->inputs[static_cast<size_t>(source_index)];
        task.options = options;
        frame_config(state,task.source,task.options.conversion);
        if (selected.size() > 1u || state->inputs.size() > 1u) task.options.base_name.clear();
        try {
          task.output = task_output_path(task.source, task.options,
              cached_gainmap_export_extension(state, task.source), &task.output);
        } catch (const std::exception& error) {
          if (selected.size() == 1) throw;
          task.status = QueueStatus::failed;
          task.reason = widen(error.what());
        }
        batch.push_back(std::move(task));
      }
      state->conversion_tasks.reserve(state->conversion_tasks.size() + batch.size());
      for (auto& task : batch) state->conversion_tasks.push_back(std::move(task));
    }
    sync_task_list(state);
    for (size_t i = first_new; i < state->conversion_tasks.size(); ++i) {
      const auto& task = state->conversion_tasks[i];
      if (task.status == QueueStatus::failed)
        append_log(state, HB_UI("FAILED  ") + task.source.filename().wstring() +
                          L" \u2014 " + ui::mark_known(task.reason));
    }
    EnableWindow(state->cancel_button, !state->conversion_tasks.empty());
    EnableWindow(state->remove_all_tasks, !state->conversion_tasks.empty());
  } catch (const std::exception& error) {
    append_log(state, HB_UI("FAILED  ") + ui::mark_known(widen(error.what())));
  }
}

void update_mode_ui(AppState* state, bool) {
  const int index = std::clamp(
      selected_format(state->format), 0, kHeif);
  state->active_format = index;
  auto& opt = state->format_options[static_cast<size_t>(index)];

  SendMessageW(state->gainmap_resolution, CB_SETCURSEL, opt.scale_index, 0);
  if (index == 2 || index == kExr) {
    ui::send(state->tiff_compression, CB_RESETCONTENT, 0, 0);
    ui::send(state->tiff_compression, CB_ADDSTRING, 0,
             reinterpret_cast<LPARAM>(index == kExr ? L"Deflate" : HB_UI("Compression: Deflate")));
    ui::send(state->tiff_compression, CB_ADDSTRING, 0,
             reinterpret_cast<LPARAM>(index == kExr ? HB_UI("Uncompressed") : HB_UI("Compression: Uncompressed")));
    SendMessageW(state->tiff_compression, CB_SETCURSEL, opt.compressed ? 0 : 1, 0);
  }
  SendMessageW(state->gainmap_export_format, CB_SETCURSEL, opt.extraction, 0);
  SendMessageW(state->photo_frame_check, BM_SETCHECK,
               index != 6 && state->photo_frame_enabled ? BST_CHECKED : BST_UNCHECKED, 0);
  EnableWindow(state->photo_frame_check, index != 6);
  const bool meta_allowed = index != 6 && !state->photo_frame_enabled;
  if (state->edit_workbench) {
    state->edit_workbench->set_extraction(index == 6, state->luma_mode, state->photo_frame_enabled);
  }
  SendMessageW(state->copy_exif, BM_SETCHECK,
               meta_allowed && opt.exif ? BST_CHECKED : BST_UNCHECKED, 0);
  SendMessageW(state->copy_xmp, BM_SETCHECK,
               meta_allowed && opt.xmp ? BST_CHECKED : BST_UNCHECKED, 0);
  EnableWindow(state->copy_exif, meta_allowed);
  EnableWindow(state->copy_xmp, meta_allowed);
  update_luma_summary(state);

  const bool representation_output = index == 3 || index == 5 || index == kHeif;
  const int transfer_index = std::clamp(opt.transfer, 0, representation_output ? 2 : 1);
  ui::send(state->transfer, CB_RESETCONTENT, 0, 0);
  ui::send(state->transfer, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(index == kExr ? L"FP16" : HB_UI("PQ / ST2084")));
  ui::send(state->transfer, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(index == kExr ? L"FP32" : L"HLG"));
  if (representation_output) {
    ui::send(state->transfer, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(HB_UI("Gain Map")));
  }
  SendMessageW(state->transfer, CB_SETCURSEL, transfer_index, 0);

  const int representation_index = representation_output && transfer_index == 2 ? 1 : 0;
  const bool ultrahdr_output = index == 0;
  const bool gainmap_output = ultrahdr_output ||
      (representation_output && representation_index == 1);
  const bool transfer_output =
      (index == 1 || index == 3 || index == 5 || index == kHeif) && !gainmap_output;
  ShowWindow(state->transfer, (index == kExr || transfer_output || representation_output) ? SW_SHOW : SW_HIDE);
  ShowWindow(state->representation, SW_HIDE);
  ShowWindow(state->lossless, SW_SHOW);
  ShowWindow(state->quality, SW_SHOW);
  ShowWindow(state->quality_value, SW_SHOW);
  ShowWindow(state->gainmap_resolution, gainmap_output ? SW_SHOW : SW_HIDE);
  ShowWindow(state->gainmap_channels, ultrahdr_output ? SW_SHOW : SW_HIDE);
  if (index == 5 || index == kHeif) {
    ui::send(state->depth, CB_RESETCONTENT, 0, 0);
    for (int bits : {8, 10, 12}) {
      if (bits == 8 && !(index == kHeif && gainmap_output)) continue;
      const auto label = std::to_wstring(bits) + L"-bit";
      const auto item = ui::send(state->depth, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
      SendMessageW(state->depth, CB_SETITEMDATA, item, bits);
      if (opt.encoding().depth == bits) SendMessageW(state->depth, CB_SETCURSEL, item, 0);
    }
    const auto& sampling = opt.encoding().chroma;
    SendMessageW(state->chroma, CB_SETCURSEL, sampling == "420" ? 2 : sampling == "422" ? 1 : 0, 0);
  }
  ShowWindow(state->tiff_compression, (index == 2 || index == kExr) ? SW_SHOW : SW_HIDE);
  ShowWindow(state->gainmap_export_format, index == 6 ? SW_SHOW : SW_HIDE);
  const bool selectable_gamut = has_selectable_gamut(index, opt);
  ShowWindow(state->gamut, (ultrahdr_output || selectable_gamut) ? SW_SHOW : SW_HIDE);
  ui::send(state->gamut, CB_RESETCONTENT, 0, 0);
  const auto add_gamut = [&](const wchar_t* label, int cicp) {
    const int item = static_cast<int>(ui::send(
        state->gamut, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label)));
    SendMessageW(state->gamut, CB_SETITEMDATA, item, cicp);
  };
  if (index == kExr) {
    for (int i=0; i<int(std::size(kExrLabels)); ++i) add_gamut(kExrLabels[i],i);
  } else if (ultrahdr_output) {
    add_gamut(L"Display P3", 12);
  } else if (gainmap_output) {
    add_gamut(HB_UI("Display P3"), 12);
    add_gamut(L"Rec.2020", 9);
  } else {
    add_gamut(HB_UI("Rec.2020"), 9);
    add_gamut(L"Display P3", 12);
  }
  const int desired_gamut = index == kExr
      ? int(std::find(std::begin(kExrSpaces), std::end(kExrSpaces), opt.direct_gamut) - std::begin(kExrSpaces))
      : active_gamut_for(index, opt) == "p3" ? 12 : 9;
  int selected_gamut = 0;
  const int gamut_count = static_cast<int>(SendMessageW(state->gamut, CB_GETCOUNT, 0, 0));
  for (int item = 0; item < gamut_count; ++item) {
    if (static_cast<int>(SendMessageW(state->gamut, CB_GETITEMDATA, item, 0)) == desired_gamut) {
      selected_gamut = item; break;
    }
  }
  SendMessageW(state->gamut, CB_SETCURSEL, selected_gamut, 0);
  EnableWindow(state->gamut, ultrahdr_output || selectable_gamut);
  EnableWindow(state->transfer, index == kExr || transfer_output || representation_output);
  EnableWindow(state->gainmap_resolution, gainmap_output);
  if (gainmap_output && !ultrahdr_output) {
    SendMessageW(state->gainmap_channels, CB_SETCURSEL, 1, 0);
  } else if (ultrahdr_output) {
    SendMessageW(state->gainmap_channels, CB_SETCURSEL, opt.channels, 0);
  }
  EnableWindow(state->gainmap_channels, ultrahdr_output);
  ui::set_text(state->lossless, HB_UI("Lossless"));
  const bool lossless_checked = is_effective_lossless(index, opt);
  SendMessageW(state->lossless, BM_SETCHECK,
               lossless_checked ? BST_CHECKED : BST_UNCHECKED, 0);
  EnableWindow(state->lossless, index == 3 || index == 4);

  const bool compression = is_compression_slider(index, opt);
  const int value = std::clamp(active_encoding_value(index, opt), 1, compression ? 9 : 100);
  if (state->last_encoding_format != index ||
      SendMessageW(state->quality, TBM_GETPOS, 0, 0) != value) {
    SendMessageW(state->quality, TBM_SETRANGE, TRUE,
                 compression ? MAKELPARAM(1, 9) : MAKELPARAM(1, 100));
    SendMessageW(state->quality, TBM_SETPAGESIZE, 0, compression ? 1 : 10);
    SendMessageW(state->quality, TBM_SETPOS, TRUE, value);
    ui::set_text(state->quality_value,
                   (std::to_wstring(value) + (compression ? L"" : L"%")).c_str());
    state->last_encoding_format = index;
  }
  const bool lossy = index == 0 || index == 5 || index == kHeif || !lossless_checked;
  const bool compression_level_enabled = (index != 2 && index != kExr) || opt.compressed;
  const bool gainmap_jpeg = index == 6 && opt.extraction == 3;
  EnableWindow(state->quality, ((lossy || compression) && index != 6 || gainmap_jpeg) &&
                               compression_level_enabled);
  EnableWindow(state->quality_value, ((lossy || compression) && index != 6 || gainmap_jpeg) &&
                                     compression_level_enabled);

  SendMessageW(state->use_suffix, BM_SETCHECK,
               state->use_suffix_enabled ? BST_CHECKED : BST_UNCHECKED, 0);
  if (control_text(state->name_suffix) != opt.suffix) {
    state->updating_suffix_ui = true;
    set_rich_editable_text(state, state->name_suffix, opt.suffix);
    state->updating_suffix_ui = false;
  }
  update_output_preview(state);
  RECT client{};
  GetClientRect(state->window, &client);
  layout(state, client.right, client.bottom);
}

void toggle_preview_fullscreen(AppState* s) {
  if (!s || !s->window || !s->edit_workbench) return;
  if (!s->preview_fullscreen) {
    s->fs_saved_placement.length = sizeof(s->fs_saved_placement);
    if (!GetWindowPlacement(s->window, &s->fs_saved_placement)) return;
    s->fs_saved_style = GetWindowLongPtrW(s->window, GWL_STYLE);
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(MonitorFromWindow(s->window, MONITOR_DEFAULTTONEAREST), &info);
    s->preview_fullscreen = true;
    s->edit_workbench->set_fullscreen_state(true);
    SetWindowLongPtrW(s->window, GWL_STYLE, (s->fs_saved_style & ~WS_OVERLAPPEDWINDOW) | WS_CLIPCHILDREN);
    SetWindowPos(s->window, HWND_TOP, info.rcMonitor.left, info.rcMonitor.top,
                 info.rcMonitor.right - info.rcMonitor.left,
                 info.rcMonitor.bottom - info.rcMonitor.top,
                 SWP_FRAMECHANGED | SWP_SHOWWINDOW);
  } else {
    s->preview_fullscreen = false;
    s->edit_workbench->set_fullscreen_state(false);
    SetWindowLongPtrW(s->window, GWL_STYLE, s->fs_saved_style | WS_CLIPCHILDREN);
    SetWindowPlacement(s->window, &s->fs_saved_placement);
    SetWindowPos(s->window, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
  }
  RECT cr{}; GetClientRect(s->window, &cr);
  layout(s, cr.right, cr.bottom);
}

constexpr int min_export_width = 380;
constexpr int queue_button_width = 92;
constexpr int queue_button_gap = 6;
constexpr int queue_actions_width = 3 * queue_button_width + 2 * queue_button_gap;

int min_files_width(UINT dpi) {
  return queue_actions_width + 12 + std::max(54, MulDiv(48, dpi, 96));
}

int min_preview_width(UINT dpi) {
  // 238 logical pixels of slider controls plus the gap and curve.
  return MulDiv(396, dpi, 96);
}

void layout(AppState* s, int width, int height) {
  if (s->preview_fullscreen && s->edit_workbench) {
    const UINT dpi = GetDpiForWindow(s->window);
    for (HWND ctl : {s->title, s->version, s->reset_layout, s->reset_settings, s->preview_toggle,
                     s->vertical_splitter, s->right_splitter, s->horizontal_splitter,
                     s->queue_label, s->open, s->remove, s->clear, s->queue,
                     s->source_path, s->files_splitter, s->inspector_label, s->inspector,
                     s->output_label, s->format, s->representation, s->gamut, s->transfer,
                     s->gainmap_resolution, s->gainmap_channels, s->depth, s->chroma, s->tiff_compression,
                     s->gainmap_export_format,
                     s->lossless, s->copy_exif, s->copy_xmp, s->photo_frame_check,
                     s->quality, s->quality_value, s->source_folder, s->choose_folder,
                     s->folder_path, s->base_name, s->name_suffix, s->collision,
                     s->use_suffix, s->convert, s->remove_all_tasks, s->cancel_button,
                     s->tasks_label, s->tasks, s->progress, s->activity_toggle, s->status, s->log}) {
      if (ctl) ShowWindow(ctl, SW_HIDE);
    }
    s->edit_workbench->show(true);
    s->edit_workbench->set_bounds(0, 0, width, height, dpi);
    return;
  }
  for (HWND ctl : {s->title, s->version, s->reset_layout, s->reset_settings,
                   s->preview_toggle, s->activity_toggle}) {
    if (ctl) ShowWindow(ctl, SW_SHOW);
  }
  const int margin = 24, gap = 24;
  const UINT dpi = GetDpiForWindow(s->window);
  const int pad = MulDiv(4, dpi, 96);
  HDC dc = GetDC(s->window);
  SIZE title_size{}, version_size{};
  TEXTMETRICW title_metrics{}, version_metrics{};
  const auto previous_font = SelectObject(dc, s->title_font);
  GetTextExtentPoint32W(dc, L"HDR Bridge", 10, &title_size);
  GetTextMetricsW(dc, &title_metrics);
  SelectObject(dc, s->version_font ? s->version_font : s->font);
  wchar_t version_text[256]{};
  GetWindowTextW(s->version, version_text, 256);
  GetTextExtentPoint32W(dc, version_text, static_cast<int>(wcslen(version_text)), &version_size);
  GetTextMetricsW(dc, &version_metrics);
  SelectObject(dc, previous_font);
  const int activity_width = 26 + measure_mixed_width(dc, s->font, s->cjk_font,
      control_text(s->activity_toggle)) + 8;
  ReleaseDC(s->window, dc);
  const int title_y = MulDiv(7, dpi, 96);
  const int baseline = title_y + title_metrics.tmAscent;
  const int version_y = baseline - version_metrics.tmAscent;
  const int header = std::max(42, static_cast<int>(std::max(title_y + title_metrics.tmHeight, version_y + version_metrics.tmHeight) + pad));
  const int content_top = header + 8;
  constexpr int section_height = 26;
  constexpr int section_stride = section_height + 2;
  constexpr int first_control_y = 3 + 32;
  const bool tri = s->preview_enabled;
  const int min_left = min_files_width(dpi);
  const int min_right = min_export_width;
  const int min_center = min_preview_width(dpi);
  s->narrow_preview = tri && width < 2 * (margin + gap) + min_left + min_center + min_right;
  const bool single = s->narrow_preview && !s->left_collapsed && !s->right_collapsed;
  const bool show_left = !tri || (!s->left_collapsed && (!single || s->prefer_left));
  const bool show_right = !tri || (!s->right_collapsed && (!single || !s->prefer_left));

  const int format_index = selected_format(s->format);
  const auto& opt = s->format_options[static_cast<size_t>(std::clamp(format_index, 0, kHeif))];
  const bool rep_out = format_index == 3 || format_index == 5 || format_index == kHeif;
  const int tr_idx = std::clamp(opt.transfer, 0, rep_out ? 2 : 1);
  const bool uhdr_out = format_index == 0;
  const bool gm_out = uhdr_out || (rep_out && tr_idx == 2);
  const bool tr_out = (format_index == 1 || format_index == 3 || format_index == 5 || format_index == kHeif) && !gm_out;
  const bool sel_gamut = has_selectable_gamut(format_index, opt);
  const int exp_top = content_top;
  // DeferWindowPos needs the closed combo height plus its drop-down list.
  const auto combo_height = [](HWND combo) {
    RECT bounds{};
    GetWindowRect(combo, &bounds);
    return std::max(1, static_cast<int>(bounds.bottom - bounds.top));
  };
  constexpr int row_gap = 4;
  const int format_y = exp_top + first_control_y;
  const int color_row_y = format_y + combo_height(s->format) + row_gap;
  const bool encoded = format_index == 5 || format_index == kHeif;
  const int step = combo_height(s->format) + row_gap;
  const int parameter_row_y = color_row_y + step;
  const int map_y = parameter_row_y + (encoded ? step : 0);
  const int options_y = gm_out ? map_y + step :
      format_index == 4 ? color_row_y :
      encoded || format_index == kExr ? parameter_row_y + step : parameter_row_y;
  constexpr int name_height = 30;
  const int name_y = options_y + 62 + 32 + row_gap;
  const int collision_y = name_y + name_height + row_gap;
  const int collision_height = combo_height(s->collision);
  const int action_y = collision_y + collision_height + row_gap;
  constexpr int action_height = 34;
  const int tasks_y = action_y + action_height + 8;

  const int min_body = content_top + std::max(450, tri ? MulDiv(348, dpi, 96) : 0);
  const int min_split = show_right
      ? std::max(min_body, tasks_y + section_stride + MulDiv(52, dpi, 96) + 12)
      : min_body;
  const bool folded = s->activity_collapsed;
  if (s->running) ShowWindow(s->progress, SW_SHOW);
  const bool progress_visible = (GetWindowLongPtrW(s->progress, GWL_STYLE) & WS_VISIBLE) != 0;
  const int max_activity_height = std::max(106, height - min_split);
  const int split_y = height - (folded ? (progress_visible ? 58 : 44)
      : std::clamp(s->activity_panel_height, std::min(160, max_activity_height), max_activity_height));
  ShowWindow(s->horizontal_splitter, folded ? SW_HIDE : SW_SHOW);
  ShowWindow(s->log, folded ? SW_HIDE : SW_SHOW);
  ShowWindow(s->status, folded ? SW_SHOW : SW_HIDE);
  const int content_bottom = split_y - 10;

  int left_width = 0, right_width = 0, center_x = margin, center_width = 0, right_x = width - margin;
  if (!tri) {
    const int max_right_width = std::max(470, width - margin * 2 - gap - 400);
    right_width = s->right_panel_width = std::clamp(s->right_panel_width, 470, max_right_width);
    left_width = std::max(280, width - margin * 2 - gap - right_width);
    right_x = width - margin - right_width;
  } else {
    const int usable = std::max(320, width - margin * 2);
    const int budget = usable - (show_left ? gap : 0) - (show_right ? gap : 0) - min_center;
    const int left_min = show_left ? min_left : 0;
    const int right_min = show_right ? min_right : 0;
    const int spare = std::max(0, budget - left_min - right_min);
    const int left_extra = show_left ? std::clamp(s->tri_left_width - left_min, 0, spare) : 0;
    const int right_extra = show_right ? std::clamp(s->tri_right_width - right_min, 0, spare) : 0;
    const int total = left_extra + right_extra;
    left_width = left_min + (total > spare ? MulDiv(spare, left_extra, total) : left_extra);
    right_width = right_min + (total > spare ? spare - (left_width - left_min) : right_extra);
    right_x = width - margin - right_width;
    center_x = margin + (show_left ? left_width + gap : 0);
    center_width = std::max(160, (show_right ? right_x - gap : width - margin) - center_x);
  }

  HDWP dwp = BeginDeferWindowPos(52);
  auto defer_move = [&](HWND h, int x, int y, int w, int ht) {
    if (!h) return;
    if (dwp) dwp = DeferWindowPos(dwp, h, nullptr, x, y, std::max(0, w), std::max(0, ht),
                                  SWP_NOZORDER | SWP_NOACTIVATE);
    else MoveWindow(h, x, y, std::max(0, w), std::max(0, ht), TRUE);
  };

  defer_move(s->title, margin, title_y, title_size.cx + pad, title_metrics.tmHeight + pad);
  defer_move(s->version, margin + title_size.cx + pad * 2, version_y,
             version_size.cx + pad * 2, version_metrics.tmHeight + pad);
  constexpr int reset_button_width = 144;
  constexpr int reset_button_gap = 8;
  constexpr int preview_button_width = 92;
  constexpr int preview_button_gap = 8;
  defer_move(s->preview_toggle, width - margin - preview_button_width, 7,
             preview_button_width, 30);
  defer_move(s->reset_settings,
             width - margin - preview_button_width - preview_button_gap - reset_button_width, 7,
             reset_button_width, 30);
  defer_move(s->reset_layout,
             width - margin - reset_button_width * 2 - reset_button_gap - preview_button_width - preview_button_gap, 7,
             reset_button_width, 30);

  if (show_left) {
    defer_move(s->vertical_splitter, margin + left_width + 8, content_top,
               8, std::max(40, content_bottom - content_top));
  }
  ShowWindow(s->vertical_splitter, show_left ? SW_SHOW : SW_HIDE);
  if (tri && show_right) {
    defer_move(s->right_splitter, right_x - 16, content_top,
               8, std::max(40, content_bottom - content_top));
  }
  ShowWindow(s->right_splitter, (tri && show_right) ? SW_SHOW : SW_HIDE);

  defer_move(s->horizontal_splitter, margin, split_y, width - margin * 2, 6);

  const int left_vis = show_left ? SW_SHOW : SW_HIDE;
  for (HWND ctl : {s->queue_label, s->open, s->remove, s->clear, s->queue,
                   s->source_path, s->files_splitter, s->inspector_label, s->inspector}) {
    if (ctl) ShowWindow(ctl, left_vis);
  }
  if (show_left) {
    const int queue_actions_x = margin + left_width - queue_actions_width;
    const int remove_x = queue_actions_x + queue_button_width + queue_button_gap;
    defer_move(s->queue_label, margin, content_top + 3,
               std::clamp(left_width - queue_actions_width - 12, 40, 120), section_height);
    defer_move(s->open, queue_actions_x, content_top, queue_button_width, 30);
    defer_move(s->remove, remove_x, content_top, queue_button_width, 30);
    defer_move(s->clear, remove_x + queue_button_width + queue_button_gap,
               content_top, queue_button_width, 30);
    const int available_left = std::max(300, content_bottom - content_top - 86);
    s->files_panel_height = std::clamp(s->files_panel_height, 150,
                                       std::max(150, available_left - 150));
    const int queue_height = s->files_panel_height;
    defer_move(s->queue, margin, content_top + first_control_y, left_width, queue_height);
    defer_move(s->source_path, margin, content_top + 44 + queue_height, left_width, 26);
    defer_move(s->files_splitter, margin, content_top + 72 + queue_height, left_width, 6);
    defer_move(s->inspector_label, margin, content_top + 84 + queue_height, left_width, section_height);
    const int inspector_y = content_top + 84 + queue_height + section_stride;
    defer_move(s->inspector, margin, inspector_y, left_width,
               std::max(110, content_bottom - inspector_y));
  }

  ShowWindow(s->look_label, SW_HIDE);
  ShowWindow(s->luma_summary, SW_HIDE);
  ShowWindow(s->luma_reset, SW_HIDE);

  if (!show_right) {
    for (HWND ctl : {s->output_label, s->format, s->representation, s->gamut, s->transfer,
                     s->gainmap_resolution, s->gainmap_channels, s->depth, s->chroma, s->tiff_compression,
                     s->gainmap_export_format,
                     s->lossless, s->copy_exif, s->copy_xmp, s->photo_frame_check,
                     s->quality, s->quality_value, s->source_folder, s->choose_folder,
                     s->folder_path, s->base_name, s->name_suffix, s->collision,
                     s->use_suffix, s->convert, s->remove_all_tasks, s->cancel_button,
                     s->tasks_label, s->tasks}) {
      if (ctl) ShowWindow(ctl, SW_HIDE);
    }
  } else {
    for (HWND ctl : {s->output_label, s->format, s->lossless, s->copy_exif, s->copy_xmp,
                     s->photo_frame_check, s->quality, s->quality_value,
                     s->source_folder, s->choose_folder, s->folder_path,
                     s->base_name, s->name_suffix, s->collision, s->use_suffix,
                     s->convert, s->remove_all_tasks, s->cancel_button,
                     s->tasks_label, s->tasks}) {
      if (ctl) ShowWindow(ctl, SW_SHOW);
    }
    ShowWindow(s->representation, SW_HIDE);
    ShowWindow(s->transfer, (format_index == kExr || tr_out || rep_out) ? SW_SHOW : SW_HIDE);
    ShowWindow(s->gainmap_resolution, gm_out ? SW_SHOW : SW_HIDE);
    ShowWindow(s->gainmap_channels, uhdr_out ? SW_SHOW : SW_HIDE);
    ShowWindow(s->depth, encoded ? SW_SHOW : SW_HIDE);
    ShowWindow(s->chroma, encoded ? SW_SHOW : SW_HIDE);
    ShowWindow(s->tiff_compression, (format_index == 2 || format_index == kExr) ? SW_SHOW : SW_HIDE);
    ShowWindow(s->gainmap_export_format, format_index == 6 ? SW_SHOW : SW_HIDE);
    ShowWindow(s->gamut, (uhdr_out || sel_gamut) ? SW_SHOW : SW_HIDE);

    defer_move(s->output_label, right_x, exp_top + 3, right_width, section_height);
    defer_move(s->format, right_x, format_y, right_width, combo_full_height(s->format));
    defer_move(s->representation, right_x, color_row_y, right_width, combo_full_height(s->representation));
    const int half = (right_width - 8) / 2;
    const int second = right_x + half + 8;
    const int remaining = right_width - half - 8;
    defer_move(s->gamut, right_x, color_row_y, uhdr_out || format_index == kExr ? right_width : half, combo_full_height(s->gamut));
    defer_move(s->transfer, format_index == kExr ? right_x : second, format_index == kExr ? parameter_row_y : color_row_y,
               format_index == kExr ? half : remaining, combo_full_height(s->transfer));
    defer_move(s->depth, right_x, parameter_row_y, half, combo_full_height(s->depth));
    defer_move(s->chroma, second, parameter_row_y, remaining, combo_full_height(s->chroma));
    defer_move(s->gainmap_resolution, right_x, map_y, uhdr_out ? half : right_width, combo_full_height(s->gainmap_resolution));
    defer_move(s->gainmap_channels, second, map_y, remaining, combo_full_height(s->gainmap_channels));
    defer_move(s->tiff_compression, second, format_index == kExr ? parameter_row_y : color_row_y,
               remaining, combo_full_height(s->tiff_compression));
    defer_move(s->gainmap_export_format, right_x, color_row_y, right_width, combo_full_height(s->gainmap_export_format));
    const int option_gap = 6;
    const int option_width = (right_width - option_gap * 3) / 4;
    defer_move(s->lossless, right_x, options_y, option_width, 28);
    defer_move(s->copy_exif, right_x + option_width + option_gap,
               options_y, option_width, 28);
    defer_move(s->copy_xmp, right_x + (option_width + option_gap) * 2,
               options_y, option_width, 28);
    defer_move(s->photo_frame_check, right_x + (option_width + option_gap) * 3,
               options_y, right_width - (option_width + option_gap) * 3, 28);
    defer_move(s->quality, right_x, options_y + 32, right_width - 62, 24);
    defer_move(s->quality_value, right_x + right_width - 54, options_y + 32, 54, 24);
    defer_move(s->source_folder, right_x, options_y + 64, 140, 28);
    defer_move(s->choose_folder, right_x + 146, options_y + 62, 96, 32);
    defer_move(s->folder_path, right_x + 250, options_y + 66, std::max(40, right_width - 250), 24);
    defer_move(s->base_name, right_x, name_y, right_width * 57 / 100, name_height);
    defer_move(s->name_suffix, right_x + right_width * 59 / 100, name_y,
               right_width * 41 / 100, name_height);
    const int collision_width = right_width * 70 / 100;
    defer_move(s->collision, right_x, collision_y, collision_width, combo_full_height(s->collision));
    defer_move(s->use_suffix, right_x + collision_width + 8, collision_y,
               right_width - collision_width - 8, collision_height);
    const int action_gap = 10;
    const int task_action_width = (right_width - action_gap * 2) / 3;
    defer_move(s->convert, right_x, action_y, task_action_width, action_height);
    defer_move(s->remove_all_tasks, right_x + task_action_width + action_gap,
               action_y, task_action_width, action_height);
    defer_move(s->cancel_button, right_x + (task_action_width + action_gap) * 2,
               action_y, right_width - task_action_width * 2 - action_gap * 2, action_height);
    defer_move(s->tasks_label, right_x, tasks_y, right_width, section_height);
    defer_move(s->tasks, right_x, tasks_y + section_stride, right_width,
               std::max(0, content_bottom - tasks_y - section_stride));
  }

  const int status_y = split_y + 10;
  const int activity_y = status_y + (progress_visible ? 14 : 0);
  defer_move(s->progress, margin, status_y, width - margin * 2, progress_visible ? 8 : 0);
  defer_move(s->activity_toggle, margin, activity_y, activity_width, section_height);
  defer_move(s->status, margin + activity_width + 8, activity_y,
             width - margin * 2 - activity_width - 8, section_height);
  defer_move(s->log, margin, activity_y + section_stride, width - margin * 2,
             std::max(40, height - activity_y - section_stride - margin));
  if (dwp) EndDeferWindowPos(dwp);

  if (s->edit_workbench) {
    s->edit_workbench->show(tri);
    if (tri) {
      s->edit_workbench->set_collapsed_states(
          !show_left, !show_right, s->edit_workbench->sliders_collapsed());
      s->edit_workbench->set_bounds(center_x, content_top, center_width,
                                      std::max(180, content_bottom - content_top), dpi);
    }
  }
  RedrawWindow(s->title, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
}

bool supported_source(const std::filesystem::path& path) {
  const auto extension = path.extension().wstring();
  constexpr const wchar_t* extensions[] = {L".hif", L".heic", L".heif", L".hsp", L".avif", L".jxl", L".jxr", L".wdp", L".hdp", L".png", L".tif", L".tiff", L".jpg", L".jpeg", L".jpe", L".jfif", L".webp", L".bmp", L".gif", L".exr"};
  return std::any_of(std::begin(extensions), std::end(extensions),
                     [&](const wchar_t* value) { return _wcsicmp(extension.c_str(), value) == 0; });
}

std::wstring pending_queue_summary(const std::filesystem::path& path) {
  std::wstring extension = path.extension().wstring();
  if (!extension.empty() && extension.front() == L'.') extension.erase(extension.begin());
  std::transform(extension.begin(), extension.end(), extension.begin(), towupper);
  return path.filename().wstring() + L"    " + extension + HB_UI(" • Metadata pending");
}

void request_preview(AppState* state, const std::filesystem::path& path) {
  if (!state->preview_enabled || path.empty()) return;
  cancel_preview(state);
  const uint64_t generation = ++state->preview_generation;
  if (state->edit_workbench) state->edit_workbench->clear_image();
  state->preview_source = path;
  const auto cancel = std::make_shared<std::atomic_bool>(false);
  state->preview_cancel = cancel;
  state->preview_worker.submit(state->window, generation, path, cancel, state->colors.get(path, source_stamp(path)));
}

size_t source_index(const AppState* state, const std::filesystem::path& path) {
  return static_cast<size_t>(std::find(state->inputs.begin(), state->inputs.end(), path) - state->inputs.begin());
}

void invalidate_inspection(AppState* state, const std::filesystem::path& path) {
  const auto index = source_index(state, path);
  if (index < state->input_infos.size()) {
    state->input_infos[index].reset();
    state->files_view.refresh(static_cast<int>(index));
  }
  if (state->input == path) {
    clear_preview(state);
    set_inspector_text(state, HB_UI("Inspection failed"), true);
  }
}

bool store_inspection(AppState* state, const InspectedSource& source) {
  const auto index = source_index(state, source.path);
  if (index >= state->input_infos.size()) return true;
  auto& cached = state->input_infos[index];
  const bool changed = !cached || !source.stamp.revision.valid || cached->stamp != source.stamp;
  cached = source;
  if (state->input_statuses[index].status == QueueStatus::failed)
    state->input_statuses[index].status = QueueStatus::pending;
  state->files_view.refresh(static_cast<int>(index));
  return changed;
}

hdrbridge::SourceInfo inspect_for_display(AppState* state, const std::filesystem::path& path, bool force_preview) {
  const auto index = source_index(state, path);
  const auto stamp = source_stamp(path);
  const bool hit = stamp.revision.valid && index < state->input_infos.size() &&
      state->input_infos[index] && state->input_infos[index]->stamp == stamp;
  auto info = hit ? state->input_infos[index]->info : hdrbridge::inspect(path, state->colors.get(path, stamp));
  if (!hit) store_inspection(state, {path, stamp, info});
  set_inspector_text(state, source_summary(info), true);
  if (force_preview || !hit || state->preview_source != path) request_preview(state, path);
  return info;
}

void refresh_current_source(AppState* state, bool force_preview) {
  if (state->input.empty()) return;
  try {
    inspect_for_display(state, state->input, force_preview);
    update_output_preview(state);
  } catch (const std::exception& e) {
    invalidate_inspection(state, state->input);
    append_log(state, ui::mark_known(widen(e.what())));
  }
}

void load_source(AppState* state, const std::filesystem::path& path) {
  const bool reselect = state->editing_task < 0 && state->input == path;
  state->editing_task = -1;
  ui::set_text(state->convert, HB_UI("Add to queue"));
  try {
    if (!supported_source(path)) {
      throw std::runtime_error("Select a supported image (AVIF, BMP, EXR, GIF, HEIF, HSP, JPEG, JPEG XL, JPEG XR, PNG, TIFF, or WebP).");
    }
    ui::set_text(state->status, HB_UI("Inspecting source…"));
    const auto info = inspect_for_display(state, path, false);
    state->input = path;
    ui::set_text(state->source_path, path.c_str());
    ui::set_text(state->status, HB_UI("Source ready"));
    if (!reselect)
      set_rich_editable_text(state, state->base_name,
                             state->inputs.size() > 1u ? std::wstring() : path.stem().wstring());
    set_base_name_cue(state, state->inputs.size() > 1u ? HB_UI("Per-source base names")
                                                       : HB_UI("Base name"));
    if (state->use_source_folder) {
      ui::set_text(state->folder_path, path.parent_path().c_str());
    } else if (!state->selected_folder.empty()) {
      ui::set_text(state->folder_path, state->selected_folder.c_str());
    }
    update_mode_ui(state);
    refresh_convert_button(state);
    append_log(state, HB_UI("Source inspected: ") + std::to_wstring(info.width) + L"×" + std::to_wstring(info.height) +
                      L", " + widen(info.chroma) + L", " + std::to_wstring(info.bit_depth) + L"-bit, CICP " +
                      std::to_wstring(info.primaries) + L"/" + std::to_wstring(info.transfer) + L"/" + std::to_wstring(info.matrix));
  } catch (const std::exception& e) {
    state->input = path;
    invalidate_inspection(state, path);
    state->input.clear();
    state->output.clear();
    const auto found = std::find(state->inputs.begin(), state->inputs.end(), path);
    if (found != state->inputs.end()) {
      const size_t failed_index = static_cast<size_t>(found - state->inputs.begin());
      if (failed_index < state->input_statuses.size()) {
        state->input_statuses[failed_index].status = QueueStatus::failed;
        state->files_view.refresh(static_cast<int>(failed_index));
      }
    }
    const std::wstring path_text = path.wstring();
    ui::send(state->source_path, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(path_text.c_str()));
    ui::set_text(state->output_path, HB_UI("No output yet"));
    set_base_name_cue(state, state->inputs.size() > 1u ? HB_UI("Per-source base names")
                                                       : HB_UI("Base name"));
    if (state->inputs.size() > 1u) {
      set_rich_editable_text(state, state->base_name, L"");
    }
    refresh_convert_button(state);
    ui::set_text(state->status, HB_UI("Inspection failed"));
    ui::message_box(state->window, widen(e.what()).c_str(), L"HDR Bridge", MB_OK | MB_ICONERROR);
  }
}

void add_sources(AppState* state, const std::vector<std::filesystem::path>& paths) {
  if (state->running) return;
  size_t first_added = state->inputs.size();
  for (const auto& path : paths) {
    if (!supported_source(path)) {
      append_log(state, HB_UI("Skipped unsupported file: ") + path.wstring());
      continue;
    }
    const auto absolute = std::filesystem::absolute(path).lexically_normal();
    if (std::find(state->inputs.begin(), state->inputs.end(), absolute) != state->inputs.end()) continue;
    state->inputs.push_back(absolute);
    state->input_infos.emplace_back(std::nullopt);
    state->input_statuses.emplace_back();
  }
  if (first_added >= state->inputs.size()) return;
  state->files_view.set_count(state->inputs.size());
  state->files_view.select(static_cast<int>(first_added), true);
  load_source(state, state->inputs[first_added]);
  EnableWindow(state->remove, TRUE);
  EnableWindow(state->clear, TRUE);
  ui::set_text(state->convert, HB_UI("Add to queue"));
  append_log(state, HB_UI("Batch queue: ") + std::to_wstring(state->inputs.size()) + HB_UI(" file(s), sequential processing"));
}

std::filesystem::path shell_item_path(IShellItem* item) {
  PWSTR value = nullptr;
  const HRESULT result = item->GetDisplayName(SIGDN_FILESYSPATH, &value);
  if (FAILED(result) || !value) return {};
  std::filesystem::path path(value);
  CoTaskMemFree(value);
  return path;
}

void set_dialog_initial_folder(IFileDialog* dialog, const std::filesystem::path& path) {
  if (path.empty()) return;
  IShellItem* folder = nullptr;
  if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr,
                                            IID_PPV_ARGS(&folder)))) {
    dialog->SetFolder(folder);
    folder->Release();
  }
}

void choose_source(AppState* state) {
  IFileOpenDialog* dialog = nullptr;
  HRESULT result = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&dialog));
  if (FAILED(result)) {
    ui::message_box(state->window, HB_UI("The Windows file picker could not be created."),
                L"HDR Bridge", MB_OK | MB_ICONERROR);
    return;
  }
  const COMDLG_FILTERSPEC canonical_filters[] = {
      {HB_UI("All supported images"), L"*.avif;*.bmp;*.exr;*.gif;*.heif;*.heic;*.hif;*.hsp;*.jpg;*.jpeg;*.jpe;*.jfif;*.jxl;*.jxr;*.wdp;*.hdp;*.png;*.tif;*.tiff;*.webp"},
      {L"AVIF (*.avif)", L"*.avif"},
      {L"BMP (*.bmp)", L"*.bmp"},
      {L"GIF (*.gif)", L"*.gif"},
      {L"HEIF (*.heif;*.heic;*.hif)", L"*.heif;*.heic;*.hif"},
      {L"Panasonic HLG Photo (*.hsp)", L"*.hsp"},
      {L"JPEG (*.jpg;*.jpeg;*.jpe;*.jfif)", L"*.jpg;*.jpeg;*.jpe;*.jfif"},
      {L"JPEG XL (*.jxl)", L"*.jxl"},
      {L"JPEG XR (*.jxr;*.wdp;*.hdp)", L"*.jxr;*.wdp;*.hdp"},
      {L"PNG (*.png)", L"*.png"},
      {L"OpenEXR (*.exr)", L"*.exr"},
      {L"TIFF (*.tif;*.tiff)", L"*.tif;*.tiff"},
      {L"WebP (*.webp)", L"*.webp"},
      {HB_UI("All files (*.*)"), L"*.*"}};
  DWORD options = 0;
  dialog->GetOptions(&options);
  dialog->SetOptions(options | FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST |
                     FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM);
  std::vector<std::wstring> filter_names;
  std::vector<COMDLG_FILTERSPEC> filters;
  filter_names.reserve(std::size(canonical_filters));
  for (const auto& filter : canonical_filters) filter_names.push_back(ui::render(filter.pszName));
  for (size_t index = 0; index < filter_names.size(); ++index)
    filters.push_back({filter_names[index].c_str(), canonical_filters[index].pszSpec});
  dialog->SetFileTypes(static_cast<UINT>(filters.size()), filters.data());
  dialog->SetFileTypeIndex(1);
  dialog->SetTitle(ui::render(HB_UI("Add images")).c_str());
  dialog->SetOkButtonLabel(ui::render(HB_UI("Add")).c_str());
  set_dialog_initial_folder(dialog, state->input.empty()
      ? state->selected_folder : state->input.parent_path());
  result = dialog->Show(state->window);
  if (SUCCEEDED(result)) {
    IShellItemArray* results = nullptr;
    if (SUCCEEDED(dialog->GetResults(&results)) && results) {
      DWORD count = 0;
      results->GetCount(&count);
      std::vector<std::filesystem::path> paths;
      paths.reserve(count);
      for (DWORD index = 0; index < count; ++index) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(results->GetItemAt(index, &item)) && item) {
          auto path = shell_item_path(item);
          if (!path.empty()) paths.push_back(std::move(path));
          item->Release();
        }
      }
      results->Release();
      add_sources(state, paths);
    }
  } else if (result != HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
    ui::message_box(state->window, HB_UI("The Windows file picker failed."),
                L"HDR Bridge", MB_OK | MB_ICONERROR);
  }
  dialog->Release();
}

void choose_output_folder(AppState* state) {
  IFileOpenDialog* dialog = nullptr;
  HRESULT result = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&dialog));
  if (FAILED(result)) {
    ui::message_box(state->window, HB_UI("The Windows folder picker could not be created."),
                L"HDR Bridge", MB_OK | MB_ICONERROR);
    return;
  }
  DWORD options = 0;
  dialog->GetOptions(&options);
  dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM);
  dialog->SetTitle(ui::render(HB_UI("Choose output folder")).c_str());
  dialog->SetOkButtonLabel(ui::render(HB_UI("Select folder")).c_str());
  const auto initial = !state->selected_folder.empty() ? state->selected_folder :
      (!state->input.empty() ? state->input.parent_path() : std::filesystem::path{});
  set_dialog_initial_folder(dialog, initial);
  result = dialog->Show(state->window);
  if (SUCCEEDED(result)) {
    IShellItem* item = nullptr;
    if (SUCCEEDED(dialog->GetResult(&item)) && item) {
      const auto path = shell_item_path(item);
      item->Release();
      if (!path.empty()) {
        state->selected_folder = path;
        state->use_source_folder = false;
        ui::set_text(state->folder_path, path.c_str());
        SendMessageW(state->source_folder, BM_SETCHECK, BST_UNCHECKED, 0);
        update_output_preview(state);
      }
    }
  } else if (result != HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
    ui::message_box(state->window, HB_UI("The Windows folder picker failed."),
                L"HDR Bridge", MB_OK | MB_ICONERROR);
  }
  dialog->Release();
}

void remove_selected_source(AppState* state) {
  if (state->running) return;
  const auto selected = state->files_view.selection();
  if (selected.empty()) return;
  const int first_removed = selected.front();
  bool removed_preview = false;
  for (auto it = selected.rbegin(); it != selected.rend(); ++it) {
    const int index = *it;
    if (index < 0 || static_cast<size_t>(index) >= state->inputs.size()) continue;
    const auto& removed = state->inputs[static_cast<size_t>(index)];
    if (removed == state->preview_source) {
      removed_preview = true;
      cancel_preview(state);
    }
    hdrbridge::discard_cached_input(removed);
    state->captions.erase(removed);
    state->inputs.erase(state->inputs.begin() + index);
    if (static_cast<size_t>(index) < state->input_infos.size()) {
      state->input_infos.erase(state->input_infos.begin() + index);
    }
    if (static_cast<size_t>(index) < state->input_statuses.size()) {
      state->input_statuses.erase(state->input_statuses.begin() + index);
    }
  }
  state->files_view.set_count(state->inputs.size());
  if (removed_preview || state->inputs.empty()) clear_preview(state);
  if (state->inputs.empty()) {
    hdrbridge::clear_input_cache();
    state->editing_task = -1;
    state->input.clear();
    state->output.clear();
    ui::set_text(state->source_path, HB_UI("Drop or add supported still images"));
    set_inspector_text(state, HB_UI("SOURCE INSPECTOR\r\n\r\nNo image selected"), true);
    ui::set_text(state->output_path, HB_UI("No output yet"));
    ui::set_text(state->status, HB_UI("Ready"));
    ui::set_text(state->convert, HB_UI("Add to queue"));
    set_base_name_cue(state, HB_UI("Base name"));
    refresh_convert_button(state);
    EnableWindow(state->remove, FALSE);
    EnableWindow(state->clear, FALSE);
    return;
  }
  const auto current = std::find(state->inputs.begin(), state->inputs.end(), state->input);
  const int next = current == state->inputs.end()
      ? std::min(first_removed, static_cast<int>(state->inputs.size()) - 1)
      : static_cast<int>(current - state->inputs.begin());
  state->files_view.select(next, true);
  load_source(state, state->inputs[static_cast<size_t>(next)]);
}

void clear_sources(AppState* state) {
  if (state->running) return;
  state->editing_task = -1;
  state->captions.clear();
  state->inputs.clear();
  state->input_infos.clear();
  state->input_statuses.clear();
  state->input.clear();
  state->output.clear();
  clear_preview(state);
  hdrbridge::clear_input_cache();
  state->files_view.set_count(0);
  ui::set_text(state->source_path, HB_UI("Drop or add supported still images"));
  set_inspector_text(state, HB_UI("SOURCE INSPECTOR\r\n\r\nNo image selected"), true);
  ui::set_text(state->output_path, HB_UI("No output yet"));
  ui::set_text(state->status, HB_UI("Ready"));
  ui::set_text(state->convert, HB_UI("Add to queue"));
  set_base_name_cue(state, HB_UI("Base name"));
  refresh_convert_button(state);
  EnableWindow(state->remove, FALSE);
  EnableWindow(state->clear, FALSE);
}

void set_running(AppState* state, bool running) {
  state->running = running;
  if (state->reset_settings_control) EnableWindow(state->reset_settings_control, !running);
  if (state->working_format_control) EnableWindow(state->working_format_control, !running);
  EnableWindow(state->open, !running);
  EnableWindow(state->format, !running);
  EnableWindow(state->gamut, !running);
  EnableWindow(state->transfer, !running);
  EnableWindow(state->representation, !running);
  EnableWindow(state->gainmap_resolution, !running);
  EnableWindow(state->gainmap_channels, !running && state->active_format == 0);
  EnableWindow(state->depth, !running);
  EnableWindow(state->chroma, !running);
  EnableWindow(state->gainmap_export_format, !running);
  EnableWindow(state->source_folder, !running);
  EnableWindow(state->choose_folder, !running);
  EnableWindow(state->base_name, !running);
  EnableWindow(state->name_suffix, !running);
  EnableWindow(state->use_suffix, !running);
  EnableWindow(state->collision, !running);
  EnableWindow(state->reset_settings, !running);
  // Allow scrolling and selection during conversion, but keep worker indices stable.
  EnableWindow(state->queue, TRUE);
  EnableWindow(state->remove, !running && !state->inputs.empty());
  EnableWindow(state->clear, !running && !state->inputs.empty());
  refresh_convert_button(state);
  EnableWindow(state->cancel_button, running || !state->conversion_tasks.empty());
  EnableWindow(state->remove_all_tasks, !running && !state->conversion_tasks.empty());
  ui::set_text(state->cancel_button, running ? HB_UI("Stop") : HB_UI("Start all"));
  if (!running) update_mode_ui(state);
}

void start_task_queue(AppState* state,
                      std::optional<size_t> selected_task = std::nullopt) {
  if (state->running || state->conversion_tasks.empty()) return;
  state->cancel.store(false);
  KillTimer(state->window, kProgressResetTimer);
  ShowWindow(state->progress, SW_SHOW);
  SendMessageW(state->progress, PBM_SETPOS, 0, 0);
  set_running(state, true);
  RECT client{};
  GetClientRect(state->window, &client);
  layout(state, client.right, client.bottom);
  const auto tasks = state->conversion_tasks;
  std::vector<size_t> runnable;
  if (selected_task && *selected_task < tasks.size()) {
    runnable.push_back(*selected_task);
  } else {
    for (size_t index = 0; index < tasks.size(); ++index) {
      if (tasks[index].status == QueueStatus::pending) runnable.push_back(index);
    }
  }
  if (runnable.empty()) {
    ShowWindow(state->progress, SW_HIDE);
    set_running(state, false);
    return;
  }
  const HWND window = state->window;
  std::thread([state, window, tasks, runnable, colors = state->colors, base = state->base_settings]() mutable {
    try {
      std::vector<hdrbridge::ConversionResult> results;
      size_t succeeded = 0, skipped = 0, failed = 0;
      for (size_t ordinal = 0; ordinal < runnable.size(); ++ordinal) {
        const size_t index = runnable[ordinal];
        if (state->cancel.load()) throw std::runtime_error("conversion cancelled");
        PostMessageW(window, WM_APP_ITEM_STATUS, 0,
            reinterpret_cast<LPARAM>(new ItemStatusPayload{
                index, QueueStatus::running, L"", L""}));
        try {
          const auto& source = tasks[index].source;
          auto inspected = std::make_unique<InspectedSource>(InspectedSource{source, source_stamp(source), {}});
          const auto publish = [&](bool success) {
            if (PostMessageW(window, WM_APP_SOURCE_INFO, success, reinterpret_cast<LPARAM>(inspected.get())))
              inspected.release();
          };
          auto conversion = tasks[index].options.conversion;
          auto decode = colors.get(source, inspected->stamp);
          decode.working = state->task_format.load();
          conversion.reinhard_base = (base & 1) != 0;
          conversion.preserve_sdr_base = (base & 2) != 0;
          if (conversion.mode != "gainmap-extract") conversion.decode = decode;
          try {
            inspected->info = hdrbridge::inspect(source, decode);
          } catch (...) {
            publish(false);
            throw;
          }
          const auto info = inspected->info;
          publish(true);
          if (tasks[index].options.mode == L"gainmap-extract" && !info.gain_map_present) {
            ++skipped;
            PostMessageW(window, WM_APP_ITEM_STATUS, 0,
                reinterpret_cast<LPARAM>(new ItemStatusPayload{
                    index, QueueStatus::skipped, L"", L"No gain map"}));
            const int overall = static_cast<int>((ordinal + 1u) * 100u / runnable.size());
            PostMessageW(window, WM_APP_TASK_PROGRESS, 0,
                reinterpret_cast<LPARAM>(new TaskProgressPayload{
                    index, 100, overall,
                    L"[" + std::to_wstring(ordinal + 1u) + L"/" +
                    std::to_wstring(runnable.size()) + L"] Skipped"}));
            continue;
          }
          const auto resolved_output = task_output_path(
              tasks[index].source, tasks[index].options,
              widen(info.gain_map_default_export_extension));
          PostMessageW(window, WM_APP_TASK_OUTPUT, 0,
              reinterpret_cast<LPARAM>(new TaskOutputPayload{
                  index, resolved_output}));
          auto result = hdrbridge::convert(
              tasks[index].source, resolved_output,
              conversion,
              [window, index, ordinal, count = runnable.size()](int value, const std::string& stage) {
                const int overall = static_cast<int>(
                    (ordinal * 100u + static_cast<size_t>(value)) / count);
                auto text = L"[" + std::to_wstring(ordinal + 1u) + L"/" +
                    std::to_wstring(count) + L"] " + widen(stage);
                PostMessageW(window, WM_APP_TASK_PROGRESS, 0,
                    reinterpret_cast<LPARAM>(new TaskProgressPayload{
                        index, value, overall, std::move(text)}));
              }, &state->cancel);
          PostMessageW(window, WM_APP_TASK_OUTPUT, 0,
              reinterpret_cast<LPARAM>(new TaskOutputPayload{
                  index, result.output_path}));
          PostMessageW(window, WM_APP_RESULT, 0,
              reinterpret_cast<LPARAM>(new hdrbridge::ConversionResult(result)));
          results.push_back(std::move(result));
          ++succeeded;
          PostMessageW(window, WM_APP_ITEM_STATUS, 0,
              reinterpret_cast<LPARAM>(new ItemStatusPayload{
                  index, QueueStatus::success, L"", L""}));
        } catch (const std::exception& error) {
          if (state->cancel.load()) throw;
          ++failed;
          PostMessageW(window, WM_APP_ITEM_STATUS, 0,
              reinterpret_cast<LPARAM>(new ItemStatusPayload{
                  index, QueueStatus::failed, L"", widen(error.what())}));
        }
        const int overall = static_cast<int>((ordinal + 1u) * 100u / runnable.size());
        PostMessageW(window, WM_APP_TASK_PROGRESS, 0,
            reinterpret_cast<LPARAM>(new TaskProgressPayload{
                index, 100, overall,
                L"[" + std::to_wstring(ordinal + 1u) + L"/" +
                std::to_wstring(runnable.size()) + L"] Complete"}));
      }
      PostMessageW(window, WM_APP_SUCCESS, 0,
          reinterpret_cast<LPARAM>(new SuccessPayload{
              std::move(results), succeeded, skipped, failed}));
    } catch (const std::exception& error) {
      PostMessageW(window, WM_APP_ERROR, 0,
          reinterpret_cast<LPARAM>(new std::wstring(widen(error.what()))));
    }
  }).detach();
}

HWND add_control(HWND parent, const wchar_t* cls, const wchar_t* text, DWORD style, int id) {
  HWND control = CreateWindowExW(0, cls, L"", WS_CHILD | WS_VISIBLE | style,
                                 0, 0, 10, 10, parent, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                 GetModuleHandleW(nullptr), nullptr);
  ui::set_text(control, text);
  SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
  return control;
}

void schedule_update_check_timer(AppState* state) {
  if (!state || !state->window) return;
  KillTimer(state->window, kUpdateCheckTimer);
  const auto now_ms = now_epoch_ms();
  const auto checked_ok = read_layout_qword(L"UpdateCheckedOkMs");
  const auto attempted = read_layout_qword(L"UpdateAttemptedMs");
  const auto delay_ms = std::max<std::int64_t>(
      hdrbridge::app_update::kManualCheckIntervalMs,
      hdrbridge::app_update::delay_until_automatic_check_ms(now_ms, checked_ok, attempted));
  const UINT clamped_ms = static_cast<UINT>(
      std::min<std::int64_t>(delay_ms, 24LL * 60LL * 60LL * 1000LL));
  SetTimer(state->window, kUpdateCheckTimer, clamped_ms, nullptr);
}

void set_update_available_indicator(AppState* state, bool available) {
  const auto label = available
      ? std::wstring(HDRBRIDGE_VERSION_WIDE) + HB_UI(" • update available")
      : std::wstring(HDRBRIDGE_VERSION_WIDE);
  ui::set_text(state->version, label.c_str());
  RECT client{};
  GetClientRect(state->window, &client);
  layout(state, client.right, client.bottom);
}

// Setup may run under a different administrator account after the UAC prompt.
bool allow_setup_access(HANDLE object, DWORD permissions) {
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
bool close_update_peers(const std::filesystem::path& directory) {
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

  struct Peer { AppState::Handle process; HWND window; DWORD pid; };
  std::vector<Peer> peers;
  std::vector<RM_PROCESS_INFO> owners(8);
  const auto deadline = GetTickCount64() + 15000;
  auto request = [&](const Peer& peer, bool close) {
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
      AppState::Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, pid), CloseHandle);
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
      while ((window = FindWindowExW(nullptr, window, kWindowClass, nullptr))) {
        GetWindowThreadProcessId(window, &window_pid);
        if (window_pid == pid) break;
      }
      if (!window) return false;
      peers.push_back({std::move(process), window, pid});
    }
    if (peers.empty()) return true;
    for (const auto& peer : peers) if (!request(peer, false)) return false;
    for (const auto& peer : peers) if (!request(peer, true)) return false;
    for (const auto& peer : peers) {
      const auto now = GetTickCount64();
      if (now >= deadline || WaitForSingleObject(peer.process.get(), static_cast<DWORD>(deadline - now)) != WAIT_OBJECT_0)
        return false;
    }
    peers.clear();
  }
}

void log_update_ready(AppState* state) {
  append_log(state, HB_UI("Update ready. Click the version when idle to install."));
}

void launch_ready_update(AppState* state) {
  if (!state->ready_installer || state->running) return;
  if (state->settings_window) {
    state->install_after_settings = true;
    SendMessageW(state->settings_window, WM_CLOSE, 0, 0);
    return;
  }
  if (state->install_dir.empty() || state->setup_process) return;
  const auto& installer = *state->ready_installer;
  std::string error;
  if (!hdrbridge::app_update::verify_installer(installer.path, installer.sha256, installer.size, &error)) {
    state->ready_installer.reset();
    ui::message_box(state->window, widen(error).c_str(), HB_UI("Update failed"), MB_OK | MB_ICONERROR);
    return;
  }

  // Setup signals only after elevation and target validation. Cancelling UAC keeps this session.
  const auto pid = std::to_wstring(GetCurrentProcessId());
  const auto event_name = L"Local\\HDRBridgeUpdate-" + pid;
  const auto ready = CreateEventW(nullptr, TRUE, FALSE, event_name.c_str());
  const bool duplicate = GetLastError() == ERROR_ALREADY_EXISTS;
  state->setup_ready.reset(ready);
  const auto marker = state->install_dir / L"installed.dat";
  const bool current_user = GetPrivateProfileIntW(L"Install", L"CurrentUser", 0, marker.c_str()) != 0;
  const auto args = L"/SP- /SILENT /NORESTART /NOCLOSEAPPLICATIONS /UPDATEPID=" + pid +
                    L" /UPDATEPATH=\"" + state->install_dir.wstring() + L"\"" + (current_user ? L" /CURRENTUSER" : L"");
  SHELLEXECUTEINFOW info{sizeof(info)};
  info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
  info.hwnd = state->window;
  info.lpVerb = L"open";
  info.lpFile = installer.path.c_str();
  info.lpParameters = args.c_str();
  info.nShow = SW_SHOWNORMAL;
  const bool prepared = ready && !duplicate &&
      (current_user || (allow_setup_access(ready, EVENT_MODIFY_STATE | SYNCHRONIZE) &&
                        allow_setup_access(GetCurrentProcess(), SYNCHRONIZE))) &&
      SetTimer(state->window, kSetupTimer, 150, nullptr);
  const bool launched = prepared && ShellExecuteExW(&info);
  if (!launched || !info.hProcess) {
    const bool cancelled = prepared && !launched && GetLastError() == ERROR_CANCELLED;
    KillTimer(state->window, kSetupTimer);
    state->setup_ready.reset();
    if (cancelled) log_update_ready(state);
    else ui::message_box(state->window, HB_UI("Could not launch the installer."), HB_UI("Update failed"), MB_OK | MB_ICONERROR);
    return;
  }
  state->setup_process.reset(info.hProcess);
  EnableWindow(state->window, FALSE);
}

void start_update_check(AppState* state, bool manual) {
  if (state->setup_process || state->update_busy || state->update_prompt_open) {
    if (manual) {
      state->update_manual_requested = true;
      append_log(state, HB_UI("An update check or download is already in progress."));
    } else {
      schedule_update_check_timer(state);
    }
    return;
  }
  if (manual && state->ready_installer) {
    std::error_code ec;
    const bool matches_pending = !state->pending_release ||
        hdrbridge::app_update::installer_matches_release(
            *state->ready_installer, *state->pending_release);
    if (!matches_pending || !std::filesystem::exists(state->ready_installer->path, ec)) {
      state->ready_installer.reset();
    } else {
      if (state->running) {
        ui::message_box(state->update_owner(), HB_UI("Finish the current conversion before installing."), HB_UI("Update ready"), MB_OK | MB_ICONINFORMATION);
      } else {
        state->update_prompt_open = true;
        const int choice = ui::message_box(
            state->update_owner(), HB_UI("Install the update and restart HDR Bridge?"),
            HB_UI("Update ready"), MB_YESNO | MB_ICONQUESTION);
        state->update_prompt_open = false;
        if (choice == IDYES) launch_ready_update(state);
      }
      return;
    }
  }
  const auto now_ms = now_epoch_ms();
  const auto checked_ok = read_layout_qword(L"UpdateCheckedOkMs");
  const auto attempted = read_layout_qword(L"UpdateAttemptedMs");
  if (manual && state->pending_release &&
      !hdrbridge::app_update::should_check_updates(now_ms, checked_ok, attempted, true)) {
    auto result = std::make_unique<UpdateCheckPayload>();
    result->manual = true;
    result->release = state->pending_release;
    if (PostMessageW(state->window, WM_APP_UPDATE_CHECK, 0, reinterpret_cast<LPARAM>(result.get()))) result.release();
    return;
  }
  if (!hdrbridge::app_update::should_check_updates(now_ms, checked_ok, attempted, manual)) {
    if (manual) {
      const auto seconds = std::max<std::int64_t>(
          1, (attempted + hdrbridge::app_update::kManualCheckIntervalMs - now_ms + 999) / 1000);
      const auto wait_text = HB_UI("Please wait ") + std::to_wstring(seconds) +
          HB_UI(" seconds before checking again.");
      append_log(state, wait_text);
      ui::message_box(state->update_owner(), wait_text.c_str(), HB_UI("Update check"), MB_OK | MB_ICONINFORMATION);
    }
    schedule_update_check_timer(state);
    return;
  }
  write_layout_qword(L"UpdateAttemptedMs", now_ms);
  state->update_busy = true;
  const HWND window = state->window;
  std::thread([window, manual] {
    auto result = std::make_unique<UpdateCheckPayload>();
    result->manual = manual;
    result->from_network = true;
    result->release = hdrbridge::app_update::check_latest(&result->error);
    if (PostMessageW(window, WM_APP_UPDATE_CHECK, 0, reinterpret_cast<LPARAM>(result.get()))) result.release();
  }).detach();
}

void change_language(AppState* state, ui::Language language) {
  HWND window = state->window;
  if (language == ui::language) return;
  ui::language = language;
  ui::apply_dialog_language();
  ui::refresh();
  apply_fonts(state);
  refresh_inspector(state);
  refresh_activity(state);
  set_base_name_cue(state, state->inputs.size() > 1u ? HB_UI("Per-source base names")
                                                         : HB_UI("Base name"));
  RECT client{};
  GetClientRect(window, &client);
  layout(state, client.right, client.bottom);
  RedrawWindow(window, nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
  RedrawWindow(state->title, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
}

}  // namespace
#include "frame_picker.h"
#include "input_dialog.h"
namespace {

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
  auto* state = reinterpret_cast<AppState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
  if (message == WM_CREATE) {
    LoadLibraryW(L"msftedit.dll");
    auto owned = std::make_unique<AppState>();
    ui::load_language();
    DWORD fp32 = 0, bytes = sizeof(fp32);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\HDR Bridge\\Desktop", L"LinearFP32",
                     RRF_RT_REG_DWORD, nullptr, &fp32, &bytes) == ERROR_SUCCESS && fp32)
      owned->colors.working = hdrbridge::WorkingFormat::linear_fp32;
    owned->appearance = std::min<DWORD>(2, read_layout_value(L"Appearance").value_or(0));
    owned->task_format.store(owned->colors.working);
    owned->window = window;
    owned->title = add_control(window, L"STATIC", L"HDR Bridge", SS_LEFT | SS_NOTIFY, IDC_TITLE);
    owned->version = add_control(window, L"STATIC", HDRBRIDGE_VERSION_WIDE, SS_NOTIFY, IDC_VERSION);
    HWND version_tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
        WS_POPUP | TTS_ALWAYSTIP, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
        window, nullptr, GetModuleHandleW(nullptr), nullptr);
    TOOLINFOW tip{sizeof(tip)};
    tip.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tip.hwnd = window;
    tip.uId = reinterpret_cast<UINT_PTR>(owned->version);
    tip.lpszText = LPSTR_TEXTCALLBACKW;
    SendMessageW(version_tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tip));
    tip.uId = reinterpret_cast<UINT_PTR>(owned->title);
    SendMessageW(version_tip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tip));
    owned->reset_layout = add_control(window, L"BUTTON", HB_UI("Reset layout"), BS_PUSHBUTTON, IDC_RESET_LAYOUT);
    owned->reset_settings = add_control(window, L"BUTTON", HB_UI("Reset settings"), BS_PUSHBUTTON, IDC_RESET_SETTINGS);
    owned->edit_workbench = std::make_unique<hdrbridge::desktop::EditWorkbench>();
    owned->frame_defaults.read();
    owned->edit_workbench->create(window);
    owned->edit_workbench->on_frame_menu=[raw=owned.get()](HWND anchor){ open_frame_popup(raw,anchor); };
    owned->base_settings = read_layout_value(L"BaseSettings").value_or(0) & 3;
    owned->scope_resolution = std::min<DWORD>(3, read_layout_value(L"ScopeResolution").value_or(0));
    owned->edit_workbench->set_scope_resolution(owned->scope_resolution);
    {
      wchar_t exe[MAX_PATH]{};
      GetModuleFileNameW(nullptr, exe, MAX_PATH);
      const auto base = std::filesystem::path(exe).parent_path() / L"assets";
      owned->edit_workbench->set_frame_assets(
          narrow((base / L"fonts" / L"Roboto-Bold.ttf").wstring()),
          narrow((base / L"frame-logos").wstring()));
    }
    owned->edit_workbench->on_changed = [raw = owned.get()] {
      if (!raw->edit_workbench) return;
      raw->luma_mode = raw->edit_workbench->mode();
      raw->luma_target_nits = raw->edit_workbench->target_nits();
      raw->luma_multiplier = raw->edit_workbench->multiplier();
      raw->luma_midtone_follow = raw->edit_workbench->midtone_follow();
      raw->luma_color_boost = raw->edit_workbench->color_boost();
    };
    owned->edit_workbench->on_frame_changed = [raw = owned.get()](bool on) {
      raw->photo_frame_enabled = on;
      SendMessageW(raw->photo_frame_check, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
      update_mode_ui(raw, false);
    };
    owned->edit_workbench->on_toggle_left = [raw = owned.get()] {
      if (raw->narrow_preview) {
        const bool showing = (GetWindowLongPtrW(raw->queue, GWL_STYLE) & WS_VISIBLE) != 0;
        raw->left_collapsed = showing;
        raw->prefer_left = true;
      } else raw->left_collapsed = !raw->left_collapsed;
      RECT rc{}; GetClientRect(raw->window, &rc);
      layout(raw, rc.right, rc.bottom);
    };
    owned->edit_workbench->on_toggle_right = [raw = owned.get()] {
      if (raw->narrow_preview) {
        const bool showing = (GetWindowLongPtrW(raw->tasks, GWL_STYLE) & WS_VISIBLE) != 0;
        raw->right_collapsed = showing;
        raw->prefer_left = false;
      } else raw->right_collapsed = !raw->right_collapsed;
      RECT rc{}; GetClientRect(raw->window, &rc);
      layout(raw, rc.right, rc.bottom);
    };
    owned->edit_workbench->on_toggle_fullscreen = [raw = owned.get()] {
      toggle_preview_fullscreen(raw);
    };
    owned->edit_workbench->on_error = [raw = owned.get()](const std::wstring& err) {
      append_log(raw, HB_UI("PREVIEW  ") + err);
    };
    owned->preview_toggle = add_control(window, L"BUTTON", HB_UI("Preview"), BS_PUSHBUTTON,
                                        IDC_PREVIEW_TOGGLE);
    owned->vertical_splitter = add_control(window, L"STATIC", L"", SS_NOTIFY, IDC_VERTICAL_SPLITTER);
    owned->right_splitter = add_control(window, L"STATIC", L"", SS_NOTIFY, IDC_RIGHT_SPLITTER);
    owned->horizontal_splitter = add_control(window, L"STATIC", L"", SS_NOTIFY, IDC_HORIZONTAL_SPLITTER);
    owned->files_splitter = add_control(window, L"STATIC", L"", SS_NOTIFY, IDC_FILES_SPLITTER);
    owned->queue_label = add_control(window, L"STATIC", HB_UI("FILES"), SS_LEFT, IDC_QUEUE_LABEL);
    owned->look_label = add_control(window, L"STATIC", HB_UI("LOOK"), SS_LEFT, IDC_LOOK_LABEL);
    owned->luma_summary = add_control(window, L"STATIC", HB_UI("Original (1.00×)"), SS_LEFT | SS_PATHELLIPSIS, IDC_LUMA_SUMMARY);
    owned->photo_frame_check = add_control(window, L"BUTTON", HB_UI("Frame"), BS_AUTOCHECKBOX, IDC_PHOTO_FRAME);
    owned->luma_reset = add_control(window, L"BUTTON", HB_UI("Reset"), BS_PUSHBUTTON, IDC_LUMA_RESET);
    owned->output_label = add_control(window, L"STATIC", HB_UI("EXPORT"), SS_LEFT, IDC_OUTPUT_LABEL);
    owned->inspector_label = add_control(window, L"STATIC", HB_UI("SOURCE INSPECTOR"), SS_LEFT, IDC_INSPECTOR_LABEL);
    owned->activity_toggle = add_control(window, L"BUTTON", HB_UI("ACTIVITY"),
                                         BS_PUSHBUTTON | WS_TABSTOP, IDC_ACTIVITY_TOGGLE);
    owned->tasks_label = add_control(window, L"STATIC", HB_UI("TASKS"), SS_LEFT, IDC_TASKS_LABEL);
    owned->open = add_control(window, L"BUTTON", HB_UI("Add files"), BS_PUSHBUTTON, IDC_OPEN);
    owned->source_path = add_control(window, L"STATIC", HB_UI("Drop or add supported still images"), SS_LEFT | SS_PATHELLIPSIS, IDC_SOURCE_PATH);
    owned->queue = owned->files_view.create(window, IDC_QUEUE, true);
    owned->remove = add_control(window, L"BUTTON", HB_UI("Remove"), BS_PUSHBUTTON, IDC_REMOVE);
    owned->clear = add_control(window, L"BUTTON", HB_UI("Clear"), BS_PUSHBUTTON, IDC_CLEAR);
    const auto configure_rich = [](HWND rich, bool editable) {
      if (!rich) return;
      const LRESULT lang_opts = SendMessageW(rich, EM_GETLANGOPTIONS, 0, 0);
      SendMessageW(rich, EM_SETLANGOPTIONS, 0,
                   lang_opts | IMF_UIFONTS | IMF_DUALFONT | IMF_AUTOFONT);
      SendMessageW(rich, EM_SETEDITSTYLE, SES_NOEALINEHEIGHTADJUST,
                   SES_NOEALINEHEIGHTADJUST);
      SendMessageW(rich, EM_EXLIMITTEXT, 0, 16 * 1024 * 1024);
      if (editable) SendMessageW(rich, EM_SETEVENTMASK, 0, ENM_CHANGE);
    };
    owned->inspector = add_control(window, MSFTEDIT_CLASS, L"", ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_NOHIDESEL, IDC_INSPECTOR);
    ui::captions.erase(owned->inspector);
    configure_rich(owned->inspector, false);
    constexpr DWORD kComboStyle = CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL;
    owned->format = add_control(window, WC_COMBOBOXW, L"", kComboStyle, IDC_FORMAT);
    const wchar_t* format_labels[] = {L"Ultra HDR JPEG", L"HDR PNG", L"HDR TIFF", L"JPEG XL",
                                      L"JPEG XR FP16", L"HDR AVIF", HB_UI("Extract Gain Map"), L"", L"", L"OpenEXR", L"HDR HEIF"};
    for (int id : kFormatOrder)
      ui::send(owned->format, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(format_labels[id]));
    select_format(owned->format, 0);
    owned->gamut = add_control(window, WC_COMBOBOXW, L"", kComboStyle, IDC_GAMUT);
    owned->transfer = add_control(window, WC_COMBOBOXW, L"", kComboStyle, IDC_TRANSFER);
    owned->representation = add_control(window, WC_COMBOBOXW, L"", kComboStyle, IDC_REPRESENTATION);
    ui::send(owned->representation, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"JPEG — HDR / SDR"));
    ui::send(owned->representation, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"PNG — HDR / SDR"));
    SendMessageW(owned->representation, CB_SETCURSEL, 0, 0);
    owned->gainmap_resolution = add_control(window, WC_COMBOBOXW, L"", kComboStyle, IDC_GAINMAP_RESOLUTION);
    ui::send(owned->gainmap_resolution, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(HB_UI("Gain map: 1/4")));
    ui::send(owned->gainmap_resolution, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(HB_UI("Gain map: 1/2")));
    ui::send(owned->gainmap_resolution, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(HB_UI("Gain map: Full resolution")));
    SendMessageW(owned->gainmap_resolution, CB_SETCURSEL, 2, 0);
    owned->depth = add_control(window, WC_COMBOBOXW, L"", kComboStyle, IDC_DEPTH);
    owned->chroma = add_control(window, WC_COMBOBOXW, L"", kComboStyle, IDC_CHROMA);
    for (auto label : {L"4:4:4", L"4:2:2", L"4:2:0"})
      ui::send(owned->chroma, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
    owned->gainmap_channels = add_control(window, WC_COMBOBOXW, L"", kComboStyle, IDC_GAINMAP_CHANNELS);
    ui::send(owned->gainmap_channels, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(HB_UI("Channels: Mono")));
    ui::send(owned->gainmap_channels, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(HB_UI("Channels: RGB")));
    SendMessageW(owned->gainmap_channels, CB_SETCURSEL, 1, 0);
    owned->tiff_compression = add_control(window, WC_COMBOBOXW, L"",
                                          kComboStyle,
                                          IDC_TIFF_COMPRESSION);
    ShowWindow(owned->tiff_compression, SW_HIDE);
    owned->gainmap_export_format = add_control(
        window, WC_COMBOBOXW, L"", kComboStyle,
        IDC_GAINMAP_EXPORT_FORMAT);
    for (const wchar_t* item : {HB_UI("Format: Original"),
                                HB_UI("Format: PNG"),
                                HB_UI("Format: TIFF"),
                                HB_UI("Format: JPEG")}) {
      ui::send(owned->gainmap_export_format, CB_ADDSTRING, 0,
                   reinterpret_cast<LPARAM>(item));
    }
    SendMessageW(owned->gainmap_export_format, CB_SETCURSEL, 0, 0);
    ShowWindow(owned->gainmap_export_format, SW_HIDE);
    owned->lossless = add_control(window, L"BUTTON", HB_UI("Lossless"), BS_AUTOCHECKBOX, IDC_LOSSLESS);
    owned->copy_exif = add_control(window, L"BUTTON", L"EXIF", BS_AUTOCHECKBOX, IDC_COPY_EXIF);
    owned->copy_xmp = add_control(window, L"BUTTON", L"XMP", BS_AUTOCHECKBOX, IDC_COPY_XMP);
    SendMessageW(owned->lossless, BM_SETCHECK, BST_CHECKED, 0);
    SendMessageW(owned->copy_exif, BM_SETCHECK, BST_CHECKED, 0);
    SendMessageW(owned->copy_xmp, BM_SETCHECK, BST_CHECKED, 0);
    owned->quality = add_control(window, TRACKBAR_CLASSW, L"", TBS_AUTOTICKS, IDC_QUALITY);
    SendMessageW(owned->quality, TBM_SETRANGE, TRUE, MAKELPARAM(1, 100));
    SendMessageW(owned->quality, TBM_SETPOS, TRUE, 95);
    SetWindowSubclass(owned->quality, quality_slider_subclass, 1, 0);
    owned->quality_value = add_control(window, L"STATIC", L"95%", SS_CENTER, IDC_QUALITY_VALUE);
    owned->source_folder = add_control(window, L"BUTTON", HB_UI("Source folder"), BS_AUTOCHECKBOX, IDC_SOURCE_FOLDER);
    SendMessageW(owned->source_folder, BM_SETCHECK, BST_CHECKED, 0);
    owned->choose_folder = add_control(window, L"BUTTON", HB_UI("Choose..."), BS_PUSHBUTTON, IDC_CHOOSE_FOLDER);
    owned->folder_path = add_control(window, L"STATIC", HB_UI("Source folder"), SS_LEFT | SS_PATHELLIPSIS, IDC_FOLDER_PATH);
    owned->base_name = add_control(window, MSFTEDIT_CLASS, L"", ES_AUTOHSCROLL, IDC_BASE_NAME);
    ui::captions.erase(owned->base_name);
    configure_rich(owned->base_name, true);
    owned->name_suffix = add_control(window, MSFTEDIT_CLASS, L"_ultrahdr", ES_AUTOHSCROLL, IDC_NAME_SUFFIX);
    ui::captions.erase(owned->name_suffix);
    configure_rich(owned->name_suffix, true);
    owned->collision = add_control(window, WC_COMBOBOXW, L"", kComboStyle, IDC_COLLISION);
    ui::send(owned->collision, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(HB_UI("If file exists: auto-number")));
    ui::send(owned->collision, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(HB_UI("If file exists: overwrite")));
    SendMessageW(owned->collision, CB_SETCURSEL, 0, 0);
    owned->use_suffix = add_control(window, L"BUTTON", HB_UI("Use suffix"), BS_AUTOCHECKBOX, IDC_USE_SUFFIX);
    SendMessageW(owned->use_suffix, BM_SETCHECK, BST_CHECKED, 0);
    owned->convert = add_control(window, L"BUTTON", HB_UI("Add to queue"), BS_DEFPUSHBUTTON, IDC_CONVERT);
    owned->remove_all_tasks = add_control(window, L"BUTTON", HB_UI("Remove all"), BS_PUSHBUTTON,
                                          IDC_REMOVE_ALL_TASKS);
    owned->cancel_button = add_control(window, L"BUTTON", HB_UI("Start all"), BS_PUSHBUTTON, IDC_CANCEL);
    owned->tasks = owned->tasks_view.create(window, IDC_TASKS, false);
    if (!owned->queue || !owned->tasks) return -1;
    using Event = PixelList::Event;
    owned->files_view.on_event = [window](Event event, int, int) {
      if (event == Event::remove) SendMessageW(window, WM_COMMAND, IDC_REMOVE, 0);
      else if (event == Event::select_all) SendMessageW(window, WM_APP_QUEUE_SELECT_ALL, 0, 0);
      else SendMessageW(window, WM_COMMAND,
                        MAKEWPARAM(IDC_QUEUE, event == Event::open ? LBN_DBLCLK : LBN_SELCHANGE), 0);
    };
    owned->tasks_view.on_event = [window](Event event, int from, int to) {
      if (event == Event::reorder) SendMessageW(window, WM_APP_TASK_REORDER, from, to);
      else if (event == Event::open) SendMessageW(window, WM_COMMAND, MAKEWPARAM(IDC_TASKS, LBN_DBLCLK), 0);
      else if (event == Event::edit || event == Event::remove)
        SendMessageW(window, WM_COMMAND, event == Event::edit ? ID_TASK_EDIT : ID_TASK_DELETE, 0);
    };
    owned->progress = add_control(window, PROGRESS_CLASSW, L"", PBS_SMOOTH, IDC_PROGRESS);
    SendMessageW(owned->progress, PBM_SETRANGE, 0, MAKELPARAM(0, 100));
    owned->status = add_control(window, L"STATIC", HB_UI("Ready"), SS_LEFT | SS_ENDELLIPSIS, IDC_STATUS);
    owned->output_path = add_control(window, L"STATIC", HB_UI("No output yet"), SS_LEFT | SS_PATHELLIPSIS, IDC_OUTPUT_PATH);
    owned->log = add_control(window, MSFTEDIT_CLASS, L"",
                             ES_MULTILINE | ES_READONLY | WS_VSCROLL | ES_NOHIDESEL, IDC_LOG);
    ui::captions.erase(owned->log);
    configure_rich(owned->log, false);
    EnableWindow(owned->convert, FALSE);
    EnableWindow(owned->remove, FALSE);
    EnableWindow(owned->clear, FALSE);
    EnableWindow(owned->cancel_button, FALSE);
    EnableWindow(owned->remove_all_tasks, FALSE);
    ShowWindow(owned->progress, SW_HIDE);
    for (HWND button : {owned->reset_layout, owned->reset_settings, owned->preview_toggle,
                        owned->activity_toggle, owned->open, owned->remove, owned->clear,
                        owned->choose_folder, owned->convert, owned->remove_all_tasks,
                        owned->cancel_button}) {
      SetWindowSubclass(button, button_feedback, 1, 0);
    }
    SetWindowSubclass(owned->vertical_splitter, splitter_subclass, 1, 1);
    SetWindowSubclass(owned->horizontal_splitter, splitter_subclass, 1, 2);
    SetWindowSubclass(owned->files_splitter, splitter_subclass, 1, 3);
    SetWindowSubclass(owned->right_splitter, splitter_subclass, 1, 4);
    const auto static_data = reinterpret_cast<DWORD_PTR>(owned.get());
    for (HWND panel : {owned->inspector, owned->log,
                       owned->base_name, owned->name_suffix}) {
      SetWindowSubclass(panel, panel_frame, 1, static_data);
    }
    for (HWND label : {owned->title, owned->version, owned->queue_label,
                       owned->look_label, owned->luma_summary,
                       owned->output_label, owned->inspector_label,
                       owned->tasks_label,
                       owned->source_path, owned->quality_value,
                       owned->folder_path, owned->status, owned->output_path}) {
      SetWindowSubclass(label, mixed_static_subclass, 1, static_data);
    }
    for (HWND combo : {owned->format, owned->gamut, owned->transfer,
                       owned->representation, owned->gainmap_resolution,
                       owned->gainmap_channels, owned->depth, owned->chroma,
                       owned->tiff_compression, owned->gainmap_export_format,
                       owned->collision}) {
      SetWindowSubclass(combo, combo_mixed_subclass, 1, static_data);
    }
    for (HWND rich : {owned->inspector, owned->log, owned->base_name, owned->name_suffix}) {
      SetWindowSubclass(rich, rich_edit_subclass, 1, static_data);
      SetWindowPos(rich, nullptr, 0, 0, 0, 0,
                   SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
      update_rich_insets(rich);
    }
    DragAcceptFiles(window, TRUE);
    SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(owned.release()));
    state = reinterpret_cast<AppState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    load_split_layout(state);
    load_conversion_settings(state);
    apply_fonts(state);
    apply_theme(state);
    if (state->edit_workbench) {
      if (state->preview_enabled) {
        state->edit_workbench->set_params(
            state->luma_mode, state->luma_target_nits, state->luma_multiplier,
            state->luma_midtone_follow, state->luma_color_boost, state->photo_frame_enabled);
      }
    }
    ui::set_text(state->preview_toggle,
                 state->preview_enabled ? HB_UI("Hide") : HB_UI("Preview"));
    refresh_inspector(state);
    refresh_activity(state);
    update_mode_ui(state);
    if (const auto cached = hdrbridge::app_update::parse_cached_release(
            read_layout_utf8(L"UpdateCachedRelease"))) {
      const auto comparison = hdrbridge::app_update::compare_versions(
          cached->version, HDRBRIDGE_VERSION_STRING);
      if (comparison && *comparison > 0) {
        state->pending_release = *cached;
        set_update_available_indicator(state, true);
        if (!hdrbridge::app_update::should_check_updates(
                now_epoch_ms(), read_layout_qword(L"UpdateCheckedOkMs"),
                read_layout_qword(L"UpdateAttemptedMs"), false)) {
          auto cached_offer = std::make_unique<UpdateCheckPayload>();
          cached_offer->release = state->pending_release;
          if (PostMessageW(window, WM_APP_UPDATE_CHECK, 0,
                           reinterpret_cast<LPARAM>(cached_offer.get()))) {
            cached_offer.release();
          }
        }
      } else {
        write_layout_utf8(L"UpdateCachedRelease", "");
      }
    }
    start_update_check(state, false);
    return 0;
  }
  if (!state) return DefWindowProcW(window, message, wparam, lparam);
  switch (message) {
    case WM_APP_UPDATE_PEER:
      if (static_cast<DWORD>(lparam) != GetCurrentProcessId() || state->running ||
          state->setup_process || state->update_busy || state->update_prompt_open ||
          state->settings_window || !IsWindowEnabled(window)) return 0;
      if (wparam) {
        ReplyMessage(1);
        SendMessageW(window, WM_CLOSE, 0, 0);
      }
      return 1;
    case WM_SETCURSOR:
      if (reinterpret_cast<HWND>(wparam) == state->version || reinterpret_cast<HWND>(wparam) == state->title) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
      }
      break;
    case WM_NOTIFY: {
      const auto* nmhdr = reinterpret_cast<NMHDR*>(lparam);
      if (nmhdr->code == TTN_GETDISPINFOW) {
        auto* info = reinterpret_cast<NMTTDISPINFOW*>(lparam);
        static std::wstring tooltip;
        tooltip = ui::render(info->hdr.idFrom == reinterpret_cast<UINT_PTR>(state->title)
            ? HB_UI("Settings") : HB_UI("Check for updates"));
        info->lpszText = tooltip.data();
        return 0;
      }
      if (nmhdr->code == NM_CUSTOMDRAW && state->font) {
        const auto* nm = reinterpret_cast<const NMCUSTOMDRAW*>(lparam);
        if (nm->dwDrawStage == CDDS_PREPAINT) {
          wchar_t cls[32]{};
          GetClassNameW(nm->hdr.hwndFrom, cls, 32);
          if (_wcsicmp(cls, L"Button") == 0) {
            const LONG_PTR style = GetWindowLongPtrW(nm->hdr.hwndFrom, GWL_STYLE);
            const LONG_PTR type = style & BS_TYPEMASK;
            const UINT dpi = GetDpiForWindow(window);
            if (type == BS_PUSHBUTTON || type == BS_DEFPUSHBUTTON) {
              paint_button(state, *nm);
              return CDRF_SKIPDEFAULT;
            }
            if (type == BS_CHECKBOX || type == BS_AUTOCHECKBOX) {
              HTHEME theme = OpenThemeData(nm->hdr.hwndFrom, L"BUTTON");
              if (!theme) return CDRF_DODEFAULT;
              const bool checked = SendMessageW(nm->hdr.hwndFrom, BM_GETCHECK, 0, 0) == BST_CHECKED;
              const bool disabled = (nm->uItemState & CDIS_DISABLED) != 0;
              const bool pressed = (nm->uItemState & CDIS_SELECTED) != 0;
              const bool hot = (nm->uItemState & CDIS_HOT) != 0;
              const int part_state = checked
                  ? (disabled ? CBS_CHECKEDDISABLED : pressed ? CBS_CHECKEDPRESSED :
                     hot ? CBS_CHECKEDHOT : CBS_CHECKEDNORMAL)
                  : (disabled ? CBS_UNCHECKEDDISABLED : pressed ? CBS_UNCHECKEDPRESSED :
                     hot ? CBS_UNCHECKEDHOT : CBS_UNCHECKEDNORMAL);
              FillRect(nm->hdc, &nm->rc, state->background_brush);
              SIZE box_sz{MulDiv(13, dpi, 96), MulDiv(13, dpi, 96)};
              GetThemePartSize(theme, nm->hdc, BP_CHECKBOX, part_state, nullptr, TS_TRUE, &box_sz);
              RECT box_rc{nm->rc.left,
                          nm->rc.top + ((nm->rc.bottom - nm->rc.top) - box_sz.cy) / 2,
                          nm->rc.left + box_sz.cx, 0};
              box_rc.bottom = box_rc.top + box_sz.cy;
              DrawThemeBackground(theme, nm->hdc, BP_CHECKBOX, part_state, &box_rc, nullptr);
              RECT text_rc = nm->rc;
              text_rc.left += box_sz.cx + MulDiv(6, dpi, 96);
              SetTextColor(nm->hdc, disabled ? state->muted_text_color : state->text_color);
              draw_mixed_text(nm->hdc, state->font, state->cjk_font,
                              control_text(nm->hdr.hwndFrom), text_rc,
                              DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
              if ((nm->uItemState & CDIS_FOCUS) != 0 &&
                  (SendMessageW(window, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS) == 0) {
                RECT line = text_rc;
                line.top = line.bottom - 2;
                SetDCBrushColor(nm->hdc, outline(state->dark, true));
                FillRect(nm->hdc, &line, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
              }
              CloseThemeData(theme);
              return CDRF_SKIPDEFAULT;
            }
          }
        }
      }
      break;
    }
    case WM_APP_UPDATE_CHECK: {
      std::unique_ptr<UpdateCheckPayload> result(reinterpret_cast<UpdateCheckPayload*>(lparam));
      state->update_busy = false;
      result->manual = result->manual || state->update_manual_requested;
      state->update_manual_requested = false;
      if (!result->release) {
        schedule_update_check_timer(state);
        if (result->manual) ui::message_box(state->update_owner(), widen(result->error).c_str(), HB_UI("Update check"), MB_OK | MB_ICONINFORMATION);
        return 0;
      }
      const auto comparison = hdrbridge::app_update::compare_versions(result->release->version, HDRBRIDGE_VERSION_STRING);
      if (!comparison) {
        schedule_update_check_timer(state);
        if (result->manual) ui::message_box(state->update_owner(), HB_UI("The release version could not be compared."), HB_UI("Update check"), MB_OK | MB_ICONINFORMATION);
        return 0;
      }
      if (result->from_network) {
        write_layout_qword(L"UpdateCheckedOkMs", now_epoch_ms());
      }
      if (*comparison <= 0) {
        state->pending_release.reset();
        state->ready_installer.reset();
        state->offered_update_version.clear();
        write_layout_utf8(L"UpdateCachedRelease", "");
        set_update_available_indicator(state, false);
        schedule_update_check_timer(state);
        if (result->manual) ui::message_box(state->update_owner(), HB_UI("You have the latest version."), HB_UI("Update check"), MB_OK | MB_ICONINFORMATION);
        return 0;
      }
      if (state->ready_installer &&
          !hdrbridge::app_update::installer_matches_release(
              *state->ready_installer, *result->release)) {
        state->ready_installer.reset();
        state->offered_update_version.clear();
      }
      state->pending_release = *result->release;
      if (result->from_network) {
        write_layout_utf8(L"UpdateCachedRelease",
                          hdrbridge::app_update::serialize_release(*result->release));
      }
      set_update_available_indicator(state, true);
      schedule_update_check_timer(state);
      if (state->install_dir.empty()) {
        state->offered_update_version = result->release->version;
        if (!result->manual || state->update_prompt_open) return 0;
        const auto prompt = HB_UI("Version ") + widen(result->release->version) +
            HB_UI(" is available. Open GitHub Releases to download the portable ZIP?");
        state->update_prompt_open = true;
        const int choice = ui::message_box(state->update_owner(), prompt.c_str(), HB_UI("Update available"), MB_YESNO | MB_ICONQUESTION);
        state->update_prompt_open = false;
        if (choice == IDYES) {
          const auto url = widen(result->release->html_url);
          if (reinterpret_cast<INT_PTR>(ShellExecuteW(window, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
            ui::message_box(state->update_owner(), url.c_str(), HB_UI("Update available"), MB_OK | MB_ICONINFORMATION);
        }
        return 0;
      }
      if (!result->manual) {
        if (state->settings_window) return 0;
        if (state->offered_update_version == result->release->version) return 0;
        state->offered_update_version = result->release->version;
        if (state->running) {
          append_log(state, HB_UI("Update available: ") + widen(result->release->version) + HB_UI(". Click the version to download."));
          return 0;
        }
      } else {
        state->offered_update_version = result->release->version;
      }
      if (state->update_prompt_open) return 0;
      const auto prompt = HB_UI("Version ") + widen(result->release->version) + HB_UI(" is available. Download and install it? All HDR Bridge windows will close.");
      state->update_prompt_open = true;
      const int download_choice = ui::message_box(state->update_owner(), prompt.c_str(), HB_UI("Update available"), MB_YESNO | MB_ICONQUESTION);
      state->update_prompt_open = false;
      if (download_choice != IDYES) return 0;
      state->ready_installer.reset();
      state->update_busy = true;
      auto release = std::move(*result->release);
      std::thread([window, release = std::move(release)] {
        auto payload = std::make_unique<UpdateDownloadPayload>();
        payload->path = hdrbridge::app_update::download_installer(release, {}, &payload->error);
        if (PostMessageW(window, WM_APP_UPDATE_DOWNLOAD, 0, reinterpret_cast<LPARAM>(payload.get()))) payload.release();
      }).detach();
      return 0;
    }
    case WM_APP_UPDATE_DOWNLOAD: {
      std::unique_ptr<UpdateDownloadPayload> result(reinterpret_cast<UpdateDownloadPayload*>(lparam));
      state->update_busy = false;
      state->update_manual_requested = false;
      if (!result->path) {
        write_layout_qword(L"UpdateCheckedOkMs", 0);
        write_layout_qword(L"UpdateAttemptedMs", now_epoch_ms());
        schedule_update_check_timer(state);
        ui::message_box(state->update_owner(), widen(result->error).c_str(), HB_UI("Update download failed"), MB_OK | MB_ICONERROR);
        return 0;
      }
      schedule_update_check_timer(state);
      const auto installer = *result->path;
      state->ready_installer = installer;
      if (state->running || !IsWindowEnabled(state->update_owner())) {
        log_update_ready(state);
        return 0;
      }
      launch_ready_update(state);
      return 0;
    }
    case WM_APP_TASK_REORDER: {
      if (state->running) return 0;
      const size_t from = static_cast<size_t>(wparam);
      const size_t to = static_cast<size_t>(lparam);
      if (from < state->conversion_tasks.size() && to < state->conversion_tasks.size() && from != to) {
        auto task = std::move(state->conversion_tasks[from]);
        state->conversion_tasks.erase(state->conversion_tasks.begin() + from);
        state->conversion_tasks.insert(state->conversion_tasks.begin() + to, std::move(task));
        if (state->editing_task >= 0) {
          const auto editing = static_cast<size_t>(state->editing_task);
          if (editing == from) state->editing_task = static_cast<int>(to);
          else if (from < editing && editing <= to) --state->editing_task;
          else if (to <= editing && editing < from) ++state->editing_task;
        }
        sync_task_list(state);
        state->tasks_view.select(static_cast<int>(to));
      }
      return 0;
    }
    case WM_CONTEXTMENU: {
      const HWND target = reinterpret_cast<HWND>(wparam);
      POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      if (point.x == -1 && point.y == -1) GetCursorPos(&point);
      if (target == state->queue) {
        POINT client_point = point;
        ScreenToClient(state->queue, &client_point);
        const int selected = state->files_view.hit(client_point);
        if (selected < 0) return 0;
        state->files_view.select(selected, false, state->files_view.selected(selected));
        if (static_cast<size_t>(selected) >= state->inputs.size()) return 0;
        HMENU menu = CreatePopupMenu();
        const auto selection = state->files_view.selection();
        const bool interpretable = !state->running && !selection.empty();
        ui::append_menu(menu, interpretable ? MF_STRING : MF_STRING | MF_GRAYED,
                        ID_INTERPRET_IMAGE, HB_UI("Interpret Image…"));
        ui::append_menu(menu, MF_SEPARATOR, 0, nullptr);
        ui::append_menu(menu, MF_STRING, ID_CONTEXT_OPEN, HB_UI("Open file"));
        ui::append_menu(menu, MF_STRING, ID_CONTEXT_FOLDER, HB_UI("Open containing folder"));
        ui::append_menu(menu, MF_SEPARATOR, 0, nullptr);
        ui::append_menu(menu, state->running ? MF_STRING | MF_GRAYED : MF_STRING,
                    ID_CONTEXT_REMOVE, HB_UI("Remove"));
        const UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                            point.x, point.y, 0, window, nullptr);
        DestroyMenu(menu);
        if (command == ID_INTERPRET_IMAGE && interpretable) {
          hdrbridge::desktop::InputDialog dialog;
          dialog.state = state;
          std::vector<SourceStamp> stamps;
          for (int i : selection) {
            const auto& path = state->inputs[i];
            stamps.push_back(source_stamp(path));
            dialog.draft.push_back(state->colors.get(path, stamps.back()).color);
          }
          if (!dialog.show(window)) return 0;
          bool refresh = false;
          for (size_t k = 0; k < selection.size(); ++k) {
            const auto& path = state->inputs[selection[k]];
            const auto stamp = source_stamp(path);
            if (!stamp.revision.valid || stamp != stamps[k]) {
              if (state->input == path) refresh = true;
              continue;
            }
            auto decode = state->colors.get(path, stamp);
            if (decode.color == dialog.draft[k]) continue;
            const auto& cached = state->input_infos[selection[k]];
            if (cached && cached->stamp == stamp &&
                (cached->info.gain_map_present || cached->info.color_model == "CMYK")) continue;
            decode.color = dialog.draft[k];
            try {
              auto info = hdrbridge::inspect(path, decode);
              if (decode.color == hdrbridge::InputColor{}) state->colors.overrides.erase(path);
              else state->colors.overrides[path] = {stamp, decode.color};
              store_inspection(state, {path, stamp, std::move(info)});
              if (state->input == path) refresh = true;
            } catch (const hdrbridge::UnsupportedInterpretation&) {
              continue;
            } catch (const std::exception& e) {
              append_log(state, path.filename().wstring() + L"  " + ui::mark_known(widen(e.what())));
            }
          }
          if (refresh) refresh_current_source(state, true);
          return 0;
        }
        if (command == ID_CONTEXT_REMOVE) {
          remove_selected_source(state);
          return 0;
        }
        const auto source = state->inputs[static_cast<size_t>(selected)];
        if (command == ID_CONTEXT_OPEN) ShellExecuteW(window, L"open", source.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (command == ID_CONTEXT_FOLDER) open_folder_for(window, source, true);
        return 0;
      }
      if (target == state->tasks) {
        POINT client_point = point;
        ScreenToClient(state->tasks, &client_point);
        const int hit_index = state->tasks_view.hit(client_point);
        const bool blank = hit_index < 0;
        if (!blank) state->tasks_view.select(hit_index);
        if (blank) {
          const bool has_completed = std::any_of(
              state->conversion_tasks.begin(), state->conversion_tasks.end(),
              [](const ConversionTask& task) {
                return task.status == QueueStatus::success;
              });
          HMENU menu = CreatePopupMenu();
          ui::append_menu(menu, MF_STRING | (state->running || !has_completed ? MF_GRAYED : 0),
                      ID_TASK_REMOVE_COMPLETED, HB_UI("Remove completed"));
          ui::append_menu(menu, MF_STRING | (state->running || state->conversion_tasks.empty() ? MF_GRAYED : 0),
                      ID_TASK_REMOVE_ALL, HB_UI("Remove all"));
          const UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                              point.x, point.y, 0, window, nullptr);
          DestroyMenu(menu);
          if (command == ID_TASK_REMOVE_COMPLETED) {
            if (state->editing_task >= 0 &&
                static_cast<size_t>(state->editing_task) < state->conversion_tasks.size()) {
              const auto editing = static_cast<size_t>(state->editing_task);
              if (state->conversion_tasks[editing].status == QueueStatus::success) {
                cancel_task_edit(state);
              } else {
                const auto removed_before = static_cast<int>(std::count_if(
                    state->conversion_tasks.begin(),
                    state->conversion_tasks.begin() + static_cast<std::ptrdiff_t>(editing),
                    [](const ConversionTask& task) { return task.status == QueueStatus::success; }));
                state->editing_task -= removed_before;
              }
            }
            std::erase_if(state->conversion_tasks, [](const ConversionTask& task) {
              return task.status == QueueStatus::success;
            });
            sync_task_list(state);
            EnableWindow(state->cancel_button, !state->conversion_tasks.empty());
            EnableWindow(state->remove_all_tasks, !state->conversion_tasks.empty());
          } else if (command == ID_TASK_REMOVE_ALL) {
            SendMessageW(window, WM_COMMAND,
                         MAKEWPARAM(IDC_REMOVE_ALL_TASKS, BN_CLICKED),
                         reinterpret_cast<LPARAM>(state->remove_all_tasks));
          }
          return 0;
        }
        const int selected = state->tasks_view.caret();
        if (selected < 0 || static_cast<size_t>(selected) >= state->conversion_tasks.size()) return 0;
        const auto& task = state->conversion_tasks[static_cast<size_t>(selected)];
        const bool output_ready = task.status == QueueStatus::success && std::filesystem::exists(task.output);
        HMENU menu = CreatePopupMenu();
        ui::append_menu(menu, MF_STRING | (state->running ? MF_GRAYED : 0),
                    ID_TASK_START, HB_UI("Start task"));
        ui::append_menu(menu, MF_STRING, ID_TASK_CLEAR_STATUS, HB_UI("Clear task status"));
        ui::append_menu(menu, MF_STRING | (state->running ? MF_GRAYED : 0), ID_TASK_DELETE, HB_UI("Delete task"));
        ui::append_menu(menu, MF_SEPARATOR, 0, nullptr);
        ui::append_menu(menu, MF_STRING, ID_TASK_OPEN_SOURCE, HB_UI("Open source file"));
        ui::append_menu(menu, MF_STRING, ID_TASK_SOURCE_FOLDER, HB_UI("Open source folder"));
        ui::append_menu(menu, MF_STRING | (output_ready ? 0 : MF_GRAYED), ID_TASK_OPEN_OUTPUT, HB_UI("Open converted file"));
        ui::append_menu(menu, MF_STRING | (output_ready ? 0 : MF_GRAYED), ID_TASK_OUTPUT_FOLDER, HB_UI("Open converted folder"));
        const UINT command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON,
                                            point.x, point.y, 0, window, nullptr);
        DestroyMenu(menu);
        if (command == ID_TASK_START) {
          start_task_queue(state, static_cast<size_t>(selected));
        } else if (command == ID_TASK_CLEAR_STATUS) {
          state->conversion_tasks[static_cast<size_t>(selected)].status = QueueStatus::pending;
          state->conversion_tasks[static_cast<size_t>(selected)].progress = 0;
          state->conversion_tasks[static_cast<size_t>(selected)].reason.clear();
          sync_task_list(state);
        } else if (command == ID_TASK_DELETE) {
          SendMessageW(window, WM_COMMAND, ID_TASK_DELETE, 0);
        } else if (command == ID_TASK_OPEN_SOURCE) {
          ShellExecuteW(window, L"open", task.source.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (command == ID_TASK_SOURCE_FOLDER) {
          open_folder_for(window, task.source, true);
        } else if (command == ID_TASK_OPEN_OUTPUT && output_ready) {
          ShellExecuteW(window, L"open", task.output.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (command == ID_TASK_OUTPUT_FOLDER && output_ready) {
          open_folder_for(window, task.output, true);
        }
        return 0;
      }
      break;
    }
    case WM_MEASUREITEM: {
      auto* measure = reinterpret_cast<MEASUREITEMSTRUCT*>(lparam);
      if (measure && measure->CtlType == ODT_COMBOBOX) {
        measure->itemHeight = static_cast<UINT>(MulDiv(
            20, GetDpiForWindow(window), 96));
        return TRUE;
      }
      break;
    }
    case WM_DRAWITEM: {
      auto* draw = reinterpret_cast<DRAWITEMSTRUCT*>(lparam);
      if (draw && draw->CtlType == ODT_COMBOBOX &&
          draw_combobox_item(draw, window, state->font, state->cjk_font,
                             state->dark, state->text_color,
                             state->muted_text_color, state->surface_color)) {
        return TRUE;
      }
      if (!draw || (draw->CtlID != IDC_QUEUE && draw->CtlID != IDC_TASKS) ||
          draw->itemID == static_cast<UINT>(-1)) break;
      const size_t index = static_cast<size_t>(draw->itemID);
      QueueStatus status = QueueStatus::pending;
      if (draw->CtlID == IDC_TASKS) {
        if (index < state->conversion_tasks.size()) status = state->conversion_tasks[index].status;
      } else if (index < state->input_statuses.size()) status = state->input_statuses[index].status;
      const bool selected = (draw->itemState & ODS_SELECTED) != 0;
      const bool error = status == QueueStatus::skipped || status == QueueStatus::failed;
      const bool complete = status == QueueStatus::success;
      const bool processing = status == QueueStatus::running;
      COLORREF background = state->surface_color;
      COLORREF foreground = state->text_color;
      if (selected) {
        background = error
            ? (state->dark ? RGB(91, 43, 47) : RGB(255, 225, 226))
            : (state->dark ? RGB(48, 63, 78) : RGB(219, 232, 245));
      }
      if (error) foreground = state->dark ? RGB(255, 145, 150) : RGB(178, 34, 43);
      if (complete) foreground = state->dark ? RGB(115, 215, 150) : RGB(23, 126, 68);
      if (processing) {
        foreground = state->dark ? RGB(112, 181, 255) : RGB(20, 103, 184);
        if (!selected) background = state->dark ? RGB(31, 48, 66) : RGB(226, 240, 255);
      }
      const bool hovered = (draw->itemState & ODS_HOTLIGHT) != 0;
      const bool focused = (draw->itemState & ODS_FOCUS) != 0;
      if (hovered) background = tint(background, state->text_color, state->dark ? 7 : 5);
      FillRect(draw->hDC, &draw->rcItem, state->surface_brush);
      RECT card = draw->rcItem;
      const int inset = MulDiv(2, GetDpiForWindow(window), 96);
      InflateRect(&card, -inset, draw->CtlID == IDC_TASKS ? -inset : -1);
      if (draw->CtlID == IDC_TASKS || selected || hovered || processing || focused) {
        const auto edge = focused ? outline(state->dark, true) : selected ? tint(background, outline(state->dark, true), 44)
            : draw->CtlID == IDC_TASKS ? outline(state->dark) : background;
        rounded_box(draw->hDC, card, background, edge, 5);
      }
      std::wstring text;
      if (draw->CtlID == IDC_TASKS) {
        if (index >= state->conversion_tasks.size()) return TRUE;
        text = ui::render(task_summary(state->conversion_tasks[index]));
      } else {
        if (index >= state->inputs.size()) return TRUE;
        text = ui::render(state->input_infos[index]
            ? queue_summary(state->inputs[index], state->input_infos[index]->info)
            : pending_queue_summary(state->inputs[index]));
      }
      SetBkMode(draw->hDC, TRANSPARENT);
      SetTextColor(draw->hDC, foreground);
      HGDIOBJ original_font = state->font ? SelectObject(draw->hDC, state->font) : nullptr;
      RECT text_rect = draw->rcItem;
      text_rect.left += MulDiv(9, GetDpiForWindow(window), 96);
      const int action_width = state->tasks_view.action_width();
      text_rect.right -= draw->CtlID == IDC_TASKS
          ? 2 * action_width + MulDiv(8, GetDpiForWindow(window), 96)
          : MulDiv(7, GetDpiForWindow(window), 96);
      if (draw->CtlID == IDC_TASKS) {
        const size_t split = text.find(L"\r\n");
        const std::wstring first = text.substr(0, split);
        const std::wstring second = split == std::wstring::npos ? L"" : text.substr(split + 2u);
        RECT first_rect = text_rect;
        first_rect.top += MulDiv(2, GetDpiForWindow(window), 96);
        first_rect.bottom = first_rect.top + MulDiv(19, GetDpiForWindow(window), 96);
        draw_mixed_text(draw->hDC, state->font, state->cjk_font, first,
                        first_rect, DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
        SetTextColor(draw->hDC, processing ? foreground : state->muted_text_color);
        RECT second_rect = text_rect;
        second_rect.top = first_rect.bottom;
        second_rect.bottom = second_rect.top + MulDiv(18, GetDpiForWindow(window), 96);
        draw_mixed_text(draw->hDC,
                        state->small_font ? state->small_font : state->font,
                        state->small_cjk_font ? state->small_cjk_font : state->cjk_font,
                        second, second_rect,
                        DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
        RECT item_progress = card;
        item_progress.left += MulDiv(7, GetDpiForWindow(window), 96);
        item_progress.right -= 2 * action_width + MulDiv(7, GetDpiForWindow(window), 96);
        item_progress.top = card.bottom - MulDiv(6, GetDpiForWindow(window), 96);
        item_progress.bottom = card.bottom - MulDiv(3, GetDpiForWindow(window), 96);
        HBRUSH track_brush = CreateSolidBrush(
            state->dark ? RGB(58, 63, 70) : RGB(218, 223, 228));
        FillRect(draw->hDC, &item_progress, track_brush);
        DeleteObject(track_brush);
        if (index < state->conversion_tasks.size()) {
          RECT fill = item_progress;
          fill.right = fill.left + (fill.right - fill.left) *
              std::clamp(state->conversion_tasks[index].progress, 0, 100) / 100;
          HBRUSH fill_brush = CreateSolidBrush(error
              ? RGB(190, 61, 67) : complete ? RGB(39, 156, 86) : RGB(45, 112, 190));
          FillRect(draw->hDC, &fill, fill_brush);
          DeleteObject(fill_brush);
        }
        SetTextColor(draw->hDC, foreground);
        HFONT action_font = CreateFontW(-MulDiv(15, GetDpiForWindow(window), 72), 0, 0, 0,
                                        FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                                        L"Segoe UI Symbol");
        HGDIOBJ prior_action_font = action_font ? SelectObject(draw->hDC, action_font) : nullptr;
        RECT icon_rect = draw->rcItem;
        icon_rect.left = icon_rect.right - 2 * action_width;
        RECT edit_rect = icon_rect;
        edit_rect.right = edit_rect.left + action_width;
        RECT delete_rect = icon_rect;
        delete_rect.left = edit_rect.right;
        ui::draw(draw->hDC, L"✎", -1, &edit_rect,
                  DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
        ui::draw(draw->hDC, L"×", -1, &delete_rect,
                  DT_SINGLELINE | DT_VCENTER | DT_CENTER | DT_NOPREFIX);
        if (action_font && prior_action_font) SelectObject(draw->hDC, prior_action_font);
        if (action_font) DeleteObject(action_font);
      } else {
        draw_mixed_text(draw->hDC, state->font, state->cjk_font, text,
                        text_rect, DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS);
      }
      if (original_font) SelectObject(draw->hDC, original_font);
      return TRUE;
    }
    case WM_SIZE:
      layout(state, LOWORD(lparam), HIWORD(lparam));
      return 0;
    case WM_GETMINMAXINFO: {
      auto* info = reinterpret_cast<MINMAXINFO*>(lparam);
      const UINT dpi = GetDpiForWindow(window);
      const int side = std::max(min_files_width(dpi), min_export_width);
      RECT minimum{0, 0, 72 + side + min_preview_width(dpi), 164 + MulDiv(348, dpi, 96)};
      AdjustWindowRectExForDpi(&minimum, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi);
      info->ptMinTrackSize = {std::max(980L, minimum.right - minimum.left),
                              std::max(760L, minimum.bottom - minimum.top)};
      return 0;
    }
    case WM_DROPFILES: {
      const auto drop = reinterpret_cast<HDROP>(wparam);
      const UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0);
      std::vector<std::filesystem::path> paths;
      paths.reserve(count);
      for (UINT index = 0; index < count; ++index) {
        const UINT length = DragQueryFileW(drop, index, nullptr, 0);
        std::wstring path(static_cast<size_t>(length) + 1u, L'\0');
        DragQueryFileW(drop, index, path.data(), length + 1u);
        path.resize(length);
        paths.emplace_back(std::move(path));
      }
      DragFinish(drop);
      add_sources(state, paths);
      return 0;
    }
    case WM_HSCROLL:
      if (reinterpret_cast<HWND>(lparam) == state->quality) {
        const int format_index = std::clamp(
            selected_format(state->format), 0, kHeif);
        auto& opt = state->format_options[static_cast<size_t>(format_index)];
        const bool compression = is_compression_slider(format_index, opt);
        const int value = std::clamp(
            static_cast<int>(SendMessageW(state->quality, TBM_GETPOS, 0, 0)),
            1, compression ? 9 : 100);
        active_encoding_value(format_index, opt) = value;
        ui::set_text(state->quality_value,
                       (std::to_wstring(value) + (compression ? L"" : L"%")).c_str());
      }
      return 0;
    case WM_COMMAND:
      combo_notification(wparam, lparam);
      switch (LOWORD(wparam)) {
        case IDC_TITLE:
          if (HIWORD(wparam) == STN_CLICKED) {
            hdrbridge::desktop::InputDialog dialog;
            dialog.settings = true;
            dialog.state = state;
            dialog.working = state->colors.working;
            const bool saved = dialog.show(window);
            if (saved && !state->running && dialog.working != state->colors.working) {
              state->colors.working = dialog.working;
              state->task_format.store(dialog.working);
              const DWORD value = dialog.working == hdrbridge::WorkingFormat::linear_fp32;
              RegSetKeyValueW(HKEY_CURRENT_USER, L"Software\\HDR Bridge\\Desktop", L"LinearFP32",
                              REG_DWORD, &value, sizeof(value));
              refresh_current_source(state, true);
            }
            if (state->install_after_settings) {
              state->install_after_settings = false;
              launch_ready_update(state);
            } else if (!state->update_busy && state->pending_release &&
                       state->offered_update_version != state->pending_release->version) {
              auto offer = std::make_unique<UpdateCheckPayload>();
              offer->release = state->pending_release;
              if (PostMessageW(window, WM_APP_UPDATE_CHECK, 0, reinterpret_cast<LPARAM>(offer.get()))) offer.release();
            }
          }
          return 0;
        case IDC_VERSION:
          if (HIWORD(wparam) == STN_CLICKED) start_update_check(state, true);
          return 0;
        case IDC_LUMA_RESET:
          state->luma_mode = "identity";
          state->luma_multiplier = 1.0;
          state->luma_midtone_follow = 0.50;
          state->luma_color_boost = 0.0;
          if (state->edit_workbench) {
            state->edit_workbench->set_params(
                state->luma_mode, state->luma_target_nits, state->luma_multiplier,
                state->luma_midtone_follow, state->luma_color_boost, state->photo_frame_enabled);
          }
          update_luma_summary(state);
          break;
        case IDC_PHOTO_FRAME:
          state->photo_frame_enabled =
              SendMessageW(state->photo_frame_check, BM_GETCHECK, 0, 0) == BST_CHECKED;
          if (state->edit_workbench) state->edit_workbench->set_frame_preview(state->photo_frame_enabled);
          update_mode_ui(state, false);
          break;
        case IDC_ACTIVITY_TOGGLE: {
          state->activity_collapsed = !state->activity_collapsed;
          BOOL animate = TRUE;
          SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
          if (!animate || !SetTimer(window, kActivityTimer, 15, nullptr)) {
            KillTimer(window, kActivityTimer);
            state->activity_angle = state->activity_collapsed ? 0 : 90;
          }
          RECT rc{};
          GetClientRect(window, &rc);
          layout(state, rc.right, rc.bottom);
          InvalidateRect(state->activity_toggle, nullptr, TRUE);
          save_layout(state);
          break;
        }
        case IDC_PREVIEW_TOGGLE: {
          state->preview_enabled = !state->preview_enabled;
          if (state->preview_enabled) {
            if (state->edit_workbench) {
              state->edit_workbench->set_params(
                  state->luma_mode, state->luma_target_nits, state->luma_multiplier,
                  state->luma_midtone_follow, state->luma_color_boost, state->photo_frame_enabled);
            }
            refresh_current_source(state, true);
          } else {
            cancel_preview(state);
            if (state->edit_workbench) {
              state->edit_workbench->show(false);
              state->edit_workbench->release_scope();
            }
          }
          ui::set_text(state->preview_toggle,
                         state->preview_enabled ? HB_UI("Hide") : HB_UI("Preview"));
          RECT cr{}; GetClientRect(window, &cr);
          layout(state, cr.right, cr.bottom);
          save_layout(state);
          break;
        }
        case IDC_OPEN: choose_source(state); break;
        case IDC_QUEUE:
          if (HIWORD(wparam) == LBN_SELCHANGE) {
            const int selected = state->files_view.caret();
            if (selected >= 0 && static_cast<size_t>(selected) < state->inputs.size()) {
              load_source(state, state->inputs[static_cast<size_t>(selected)]);
            }
          } else if (HIWORD(wparam) == LBN_DBLCLK) {
            const int selected = state->files_view.caret();
            if (selected >= 0 && static_cast<size_t>(selected) < state->inputs.size()) {
              ShellExecuteW(window, L"open", state->inputs[static_cast<size_t>(selected)].c_str(),
                            nullptr, nullptr, SW_SHOWNORMAL);
            }
          }
          break;
        case IDC_TASKS:
          if (HIWORD(wparam) == LBN_DBLCLK) {
            const int selected = state->tasks_view.caret();
            if (selected >= 0 && static_cast<size_t>(selected) < state->conversion_tasks.size()) {
              const auto& task = state->conversion_tasks[static_cast<size_t>(selected)];
              if (task.status == QueueStatus::success && std::filesystem::exists(task.output)) {
                ShellExecuteW(window, L"open", task.output.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
              }
            }
          }
          break;
        case ID_TASK_DELETE: {
          if (state->running) break;
          const int selected = state->tasks_view.caret();
          if (selected >= 0 && static_cast<size_t>(selected) < state->conversion_tasks.size()) {
            state->conversion_tasks.erase(state->conversion_tasks.begin() + selected);
            if (selected == state->editing_task) cancel_task_edit(state);
            else if (selected < state->editing_task) --state->editing_task;
            sync_task_list(state);
            EnableWindow(state->cancel_button, !state->conversion_tasks.empty());
            EnableWindow(state->remove_all_tasks, !state->conversion_tasks.empty());
          }
          break;
        }
        case ID_TASK_EDIT: {
          if (state->running) break;
          const int selected = state->tasks_view.caret();
          if (selected >= 0 && static_cast<size_t>(selected) < state->conversion_tasks.size()) {
            if (!state->has_main_backup) {
              state->format_options[static_cast<size_t>(state->active_format)].suffix =
                  control_text(state->name_suffix);
              state->backup_format_options = state->format_options;
              state->backup_active_format = state->active_format;
              state->backup_use_suffix = state->use_suffix_enabled;
              state->backup_use_source_folder = state->use_source_folder;
              state->backup_selected_folder = state->selected_folder;
              state->backup_collision = std::clamp(static_cast<int>(
                  SendMessageW(state->collision, CB_GETCURSEL, 0, 0)), 0, 1);
              state->backup_luma_mode = state->luma_mode;
              state->backup_luma_target_nits = state->luma_target_nits;
              state->backup_luma_multiplier = state->luma_multiplier;
              state->backup_luma_midtone_follow = state->luma_midtone_follow;
              state->backup_luma_color_boost = state->luma_color_boost;
              state->backup_photo_frame_enabled = state->photo_frame_enabled;
              state->has_main_backup = true;
            }
            const auto& task = state->conversion_tasks[static_cast<size_t>(selected)];
            state->task_frame=state->frame_defaults;
            state->task_frame.load_task(task.options.conversion);
            state->task_text={{},task.options.conversion.frame_caption1,task.options.conversion.frame_caption2};
            state->editing_task = selected;
            state->input = task.source;
            sync_frame(state);
            state->luma_mode = task.options.conversion.luma_mode;
            state->luma_target_nits = task.options.conversion.luma_target_nits;
            state->luma_multiplier = task.options.conversion.luma_multiplier;
            state->luma_midtone_follow = task.options.conversion.luma_midtone_follow;
            state->luma_color_boost = task.options.conversion.luma_color_boost;
            state->photo_frame_enabled = task.options.conversion.photo_frame;
            if (state->edit_workbench) {
              state->edit_workbench->set_params(
                  state->luma_mode, state->luma_target_nits, state->luma_multiplier,
                  state->luma_midtone_follow, state->luma_color_boost, state->photo_frame_enabled);
            }
            refresh_current_source(state, true);
            const std::wstring task_source_text = task.source.wstring();
            ui::send(state->source_path, WM_SETTEXT, 0, reinterpret_cast<LPARAM>(task_source_text.c_str()));
            const int format_index = std::clamp(index_for_mode(task.options.mode), 0, kHeif);
            state->active_format = format_index;
            auto& opt = state->format_options[static_cast<size_t>(format_index)];
            const int quality = format_index == 1
                ? task.options.conversion.png_compression_level
                : format_index == kExr ? task.options.conversion.exr_compression_level
                : format_index == 2 ? task.options.conversion.tiff_compression_level
                : task.options.conversion.base_quality;
            opt.quality = std::clamp(quality, 1, (format_index == 1 || format_index == 2 || format_index == kExr) ? 9 : 100);
            if (format_index == kExr) opt.compressed = task.options.conversion.exr_compressed;
            if (format_index == 2) {
              opt.compressed = task.options.conversion.tiff_compressed;
            } else if (format_index == 3 || format_index == 4) {
              opt.lossless = task.options.conversion.lossless;
            }
            opt.exif = task.options.raw_exif;
            opt.xmp = task.options.raw_xmp;
            opt.scale_index = task.options.conversion.gainmap_scale == 1 ? 2 :
                              task.options.conversion.gainmap_scale == 4 ? 0 : 1;
            opt.channels = task.options.conversion.multi_channel_gainmap ? 1 : 0;
            const auto& gm_format = task.options.conversion.gainmap_export_format;
            opt.extraction = gm_format == "png" ? 1 : gm_format == "tiff" ? 2 :
                             gm_format == "jpeg" ? 3 : 0;
            opt.transfer = format_index == kExr ? int(task.options.conversion.exr_float) : task.options.conversion.output_representation == "gainmap" ? 2 :
                           task.options.conversion.output_transfer == "hlg" ? 1 : 0;
            if (format_index == 5 || format_index == kHeif) {
              opt.encoding().depth = task.options.conversion.bit_depth;
              opt.encoding().chroma = task.options.conversion.chroma;
            }
            if (format_index == kExr || task.options.conversion.output_gamut == "p3" ||
                task.options.conversion.output_gamut == "rec2020") {
              set_active_gamut(format_index, opt, task.options.conversion.output_gamut);
            }
            opt.suffix = task.options.suffix;
            state->use_suffix_enabled = task.options.use_suffix;
            state->last_encoding_format = -1;
            select_format(state->format, format_index);
            SendMessageW(state->collision, CB_SETCURSEL,
                         task.options.collision == hdrbridge::desktop::CollisionPolicy::overwrite ? 1 : 0, 0);
            state->use_source_folder = task.options.use_source_folder;
            state->selected_folder = task.options.selected_folder;
            SendMessageW(state->source_folder, BM_SETCHECK,
                         state->use_source_folder ? BST_CHECKED : BST_UNCHECKED, 0);
            ui::set_text(state->folder_path,
                           (state->use_source_folder ? task.source.parent_path()
                                                     : state->selected_folder).c_str());
            ui::set_text(state->convert, HB_UI("Update task"));
            update_mode_ui(state, false);
            set_rich_editable_text(state, state->base_name, task.options.base_name);
            set_base_name_cue(state, HB_UI("Base name"));
            EnableWindow(state->convert, TRUE);
            update_output_preview(state);
          }
          break;
        }
        case IDC_REMOVE: remove_selected_source(state); break;
        case IDC_CLEAR: clear_sources(state); break;
        case IDC_RESET_LAYOUT: {
          state->right_panel_width = 620;
          state->tri_left_width = 500;
          state->tri_right_width = 500;
          KillTimer(window, kActivityTimer);
          state->activity_angle = 90;
          state->activity_collapsed = false;
          state->prefer_left = false;
          state->activity_panel_height = 210;
          InvalidateRect(state->activity_toggle, nullptr, TRUE);
          state->files_panel_height = 270;
          state->left_collapsed = false;
          state->right_collapsed = false;
          if (state->edit_workbench) {
            state->edit_workbench->set_collapsed_states(false, false, false);
          }
          RECT rect{};
          GetClientRect(window, &rect);
          layout(state, rect.right, rect.bottom);
          save_layout(state);
          break;
        }
        case IDC_RESET_SETTINGS: {
          hdrbridge::desktop::InputDialog prompt;
          prompt.state = state;
          prompt.prompt_type = hdrbridge::desktop::InputDialog::Prompt::reset_output;
          if (!prompt.show(window)) break;
          reset_conversion_settings(state);
          save_layout(state);
          break;
        }
        case IDC_FORMAT:
          if (HIWORD(wparam) == CBN_SELCHANGE) {
            const int prev_format = state->active_format;
            const int next_format = std::clamp(
                selected_format(state->format), 0, kHeif);
            if (prev_format >= 0 && prev_format <= kHeif && prev_format != next_format) {
              state->format_options[static_cast<size_t>(prev_format)].suffix =
                  control_text(state->name_suffix);
              carry_custom_suffix(
                  prev_format,
                  state->format_options[static_cast<size_t>(prev_format)],
                  next_format,
                  state->format_options[static_cast<size_t>(next_format)]);
            }
            state->active_format = next_format;
            update_mode_ui(state);
          }
          break;
        case IDC_CHROMA:
        case IDC_DEPTH:
          if (HIWORD(wparam) == CBN_SELCHANGE) {
            auto& opt = state->format_options[state->active_format];
            if (LOWORD(wparam) == IDC_CHROMA) {
              const auto sel = SendMessageW(state->chroma, CB_GETCURSEL, 0, 0);
              if (sel < 0) break;
              opt.encoding().chroma = sel == 2 ? "420" : sel == 1 ? "422" : "444";
            } else {
              const auto sel = SendMessageW(state->depth, CB_GETCURSEL, 0, 0);
              if (sel < 0) break;
              const auto depth = SendMessageW(state->depth, CB_GETITEMDATA, sel, 0);
              if (depth == CB_ERR) break;
              const bool automatic = control_text(state->name_suffix) ==
                  default_suffix_for_format(state->active_format, opt.transfer, opt.direct.depth);
              opt.encoding().depth = static_cast<int>(depth);
              if (automatic) {
                opt.suffix = default_suffix_for_format(state->active_format, opt.transfer, opt.direct.depth);
                update_mode_ui(state);
              }
            }
          }
          break;
        case IDC_TRANSFER:
          if (HIWORD(wparam) == CBN_SELCHANGE) {
            auto& opt = state->format_options[static_cast<size_t>(state->active_format)];
            const auto old_default =
                default_suffix_for_format(state->active_format, opt.transfer, opt.direct.depth);
            const int max_transfer =
                (state->active_format == 3 || state->active_format == 5 || state->active_format == kHeif) ? 2 : 1;
            opt.transfer = std::clamp(
                static_cast<int>(SendMessageW(state->transfer, CB_GETCURSEL, 0, 0)),
                0, max_transfer);
            if (control_text(state->name_suffix) == old_default) {
              opt.suffix = default_suffix_for_format(state->active_format, opt.transfer, opt.direct.depth);
            }
            update_mode_ui(state);
          }
          break;
        case IDC_GAMUT:
          if (HIWORD(wparam) == CBN_SELCHANGE) {
            const int sel = static_cast<int>(SendMessageW(state->gamut, CB_GETCURSEL, 0, 0));
            const int cicp = sel == CB_ERR ? 9 : static_cast<int>(
                SendMessageW(state->gamut, CB_GETITEMDATA, sel, 0));
            set_active_gamut(state->active_format,
                             state->format_options[static_cast<size_t>(state->active_format)],
                             state->active_format == kExr ? kExrSpaces[std::clamp(cicp, 0, 5)] : cicp == 12 ? "p3" : "rec2020");
            update_mode_ui(state);
          }
          break;
        case IDC_REPRESENTATION:
          if (HIWORD(wparam) == CBN_SELCHANGE) update_mode_ui(state);
          break;
        case IDC_GAINMAP_RESOLUTION:
          if (HIWORD(wparam) == CBN_SELCHANGE) {
            state->format_options[static_cast<size_t>(state->active_format)].scale_index =
                std::clamp(static_cast<int>(SendMessageW(
                    state->gainmap_resolution, CB_GETCURSEL, 0, 0)), 0, 2);
          }
          break;
        case IDC_GAINMAP_CHANNELS:
          if (HIWORD(wparam) == CBN_SELCHANGE && state->active_format == 0) {
            state->format_options[static_cast<size_t>(state->active_format)].channels =
                std::clamp(static_cast<int>(SendMessageW(
                    state->gainmap_channels, CB_GETCURSEL, 0, 0)), 0, 1);
          }
          break;
        case IDC_LOSSLESS:
          if (state->active_format == 3 || state->active_format == 4) {
            state->format_options[static_cast<size_t>(state->active_format)].lossless =
                SendMessageW(state->lossless, BM_GETCHECK, 0, 0) == BST_CHECKED;
          }
          update_mode_ui(state);
          break;
        case IDC_COPY_EXIF:
          if (!state->photo_frame_enabled) {
            state->format_options[static_cast<size_t>(state->active_format)].exif =
                SendMessageW(state->copy_exif, BM_GETCHECK, 0, 0) == BST_CHECKED;
          }
          break;
        case IDC_COPY_XMP:
          if (!state->photo_frame_enabled) {
            state->format_options[static_cast<size_t>(state->active_format)].xmp =
                SendMessageW(state->copy_xmp, BM_GETCHECK, 0, 0) == BST_CHECKED;
          }
          break;
        case IDC_TIFF_COMPRESSION:
          if (HIWORD(wparam) == CBN_SELCHANGE) {
            state->format_options[static_cast<size_t>(state->active_format)].compressed =
                SendMessageW(state->tiff_compression, CB_GETCURSEL, 0, 0) != 1;
            update_mode_ui(state);
          }
          break;
        case IDC_GAINMAP_EXPORT_FORMAT:
          if (HIWORD(wparam) == CBN_SELCHANGE) {
            state->format_options[static_cast<size_t>(state->active_format)].extraction =
                std::clamp(static_cast<int>(SendMessageW(
                    state->gainmap_export_format, CB_GETCURSEL, 0, 0)), 0, 3);
            update_mode_ui(state);
          }
          break;
        case IDC_SOURCE_FOLDER: {
          state->use_source_folder =
              SendMessageW(state->source_folder, BM_GETCHECK, 0, 0) == BST_CHECKED;
          const auto& folder_source = (state->editing_task >= 0 &&
              static_cast<size_t>(state->editing_task) < state->conversion_tasks.size())
              ? state->conversion_tasks[static_cast<size_t>(state->editing_task)].source
              : state->input;
          if (state->use_source_folder && !folder_source.empty()) {
            ui::set_text(state->folder_path, folder_source.parent_path().c_str());
          } else if (!state->use_source_folder && !state->selected_folder.empty()) {
            ui::set_text(state->folder_path, state->selected_folder.c_str());
          }
          update_output_preview(state);
          break;
        }
        case IDC_CHOOSE_FOLDER: choose_output_folder(state); break;
        case IDC_BASE_NAME:
          if (HIWORD(wparam) == EN_CHANGE) update_output_preview(state);
          break;
        case IDC_NAME_SUFFIX:
          if (HIWORD(wparam) == EN_CHANGE && !state->updating_suffix_ui) {
            state->format_options[static_cast<size_t>(state->active_format)].suffix =
                control_text(state->name_suffix);
            update_output_preview(state);
          }
          break;
        case IDC_COLLISION:
          if (HIWORD(wparam) == CBN_SELCHANGE) update_output_preview(state);
          break;
        case IDC_USE_SUFFIX:
          state->use_suffix_enabled =
              SendMessageW(state->use_suffix, BM_GETCHECK, 0, 0) == BST_CHECKED;
          update_output_preview(state);
          break;
        case IDC_CONVERT: add_or_update_task(state); break;
        case IDC_CANCEL:
          if (state->running) {
            state->cancel.store(true);
            append_log(state, HB_UI("Cancellation requested"));
          } else {
            start_task_queue(state);
          }
          break;
        case IDC_REMOVE_ALL_TASKS:
          if (!state->running) {
            state->conversion_tasks.clear();
            cancel_task_edit(state);
            sync_task_list(state);
            EnableWindow(state->cancel_button, FALSE);
            EnableWindow(state->remove_all_tasks, FALSE);
          }
          break;
      }
      return 0;
    case WM_APP_PREVIEW_READY: {
      std::unique_ptr<PreviewPayload> payload(
          reinterpret_cast<PreviewPayload*>(lparam));
      if (payload->generation == state->preview_generation && state->preview_enabled) {
        if (state->edit_workbench) {
          sync_frame(state);
          state->edit_workbench->set_image(payload->image, std::move(payload->mip_levels));
        }
      }
      return 0;
    }
    case WM_APP_PREVIEW_ERROR: {
      std::unique_ptr<PreviewErrorPayload> payload(
          reinterpret_cast<PreviewErrorPayload*>(lparam));
      if (payload->generation == state->preview_generation && state->preview_enabled) {
        state->preview_source.clear();
        if (state->edit_workbench) state->edit_workbench->clear_image();
        append_log(state, HB_UI("PREVIEW  ") + ui::mark_known(payload->error));
      }
      return 0;
    }
    case WM_APP_PROGRESS: {
      std::unique_ptr<std::wstring> stage(reinterpret_cast<std::wstring*>(lparam));
      const bool was_vis = IsWindowVisible(state->progress) != FALSE;
      ShowWindow(state->progress, SW_SHOW);
      if (!was_vis) {
        RECT cr{}; GetClientRect(window, &cr);
        layout(state, cr.right, cr.bottom);
      }
      SendMessageW(state->progress, PBM_SETPOS, wparam, 0);
      ui::set_text(state->status, ui::mark_progress(*stage).c_str());
      append_log(state, std::to_wstring(wparam) + L"%  " + ui::mark_progress(*stage));
      return 0;
    }
    case WM_APP_TASK_PROGRESS: {
      std::unique_ptr<TaskProgressPayload> item(
          reinterpret_cast<TaskProgressPayload*>(lparam));
      if (item->index < state->conversion_tasks.size()) {
        state->conversion_tasks[item->index].progress =
            std::clamp(item->item_progress, 0, 100);
        state->tasks_view.refresh(static_cast<int>(item->index));
      }
      ShowWindow(state->progress, SW_SHOW);
      SendMessageW(state->progress, PBM_SETPOS, item->overall_progress, 0);
      ui::set_text(state->status, ui::mark_progress(item->stage).c_str());
      return 0;
    }
    case WM_APP_TASK_OUTPUT: {
      std::unique_ptr<TaskOutputPayload> item(
          reinterpret_cast<TaskOutputPayload*>(lparam));
      if (item->index < state->conversion_tasks.size()) {
        state->conversion_tasks[item->index].output = std::move(item->output);
        state->tasks_view.refresh(static_cast<int>(item->index));
      }
      return 0;
    }
    case WM_APP_ITEM_STATUS: {
      std::unique_ptr<ItemStatusPayload> item(
          reinterpret_cast<ItemStatusPayload*>(lparam));
      if (item->index < state->conversion_tasks.size()) {
        state->conversion_tasks[item->index].status = item->status;
        state->conversion_tasks[item->index].progress =
            item->status == QueueStatus::success ? 100 :
            item->status == QueueStatus::running ? 0 :
            state->conversion_tasks[item->index].progress;
        state->conversion_tasks[item->index].reason = item->reason;
        state->tasks_view.refresh(static_cast<int>(item->index));
      }
      if (item->status == QueueStatus::skipped) {
        append_log(state, HB_UI("SKIPPED  ") + state->conversion_tasks[item->index].source.filename().wstring() +
                          L" \u2014 " + ui::mark_known(item->reason));
      } else if (item->status == QueueStatus::failed) {
        append_log(state, HB_UI("FAILED  ") + state->conversion_tasks[item->index].source.filename().wstring() +
                          L" \u2014 " + ui::mark_known(item->reason));
      }
      return 0;
    }
    case WM_APP_SUCCESS: {
      std::unique_ptr<SuccessPayload> payload(reinterpret_cast<SuccessPayload*>(lparam));
      set_running(state, false);
      SendMessageW(state->progress, PBM_SETPOS, 100, 0);
      SetTimer(window, kProgressResetTimer, 850, nullptr);
      const std::wstring summary =
          HB_UI("Complete \u2014 ") + std::to_wstring(payload->succeeded) + HB_UI(" succeeded / ") +
          std::to_wstring(payload->skipped) + HB_UI(" skipped / ") +
          std::to_wstring(payload->failed) + HB_UI(" failed");
      ui::set_text(state->status, summary.c_str());
      append_log(state, HB_UI("BATCH SUMMARY  ") + std::to_wstring(payload->succeeded) +
                        HB_UI(" succeeded / ") + std::to_wstring(payload->skipped) +
                        HB_UI(" skipped / ") + std::to_wstring(payload->failed) + HB_UI(" failed"));
      if (payload->results.empty()) {
        state->output.clear();
        ui::set_text(state->output_path, HB_UI("No output generated"));
        return 0;
      }
      state->output = payload->results.back().output_path;
      return 0;
    }
    case WM_APP_SOURCE_INFO: {
      std::unique_ptr<InspectedSource> source(reinterpret_cast<InspectedSource*>(lparam));
      if (source_stamp(source->path) != source->stamp) return 0;
      state->colors.get(source->path, source->stamp);
      if (!wparam) {
        invalidate_inspection(state, source->path);
        return 0;
      }
      const bool changed = store_inspection(state, *source);
      if (state->input == source->path && changed) {
        set_inspector_text(state, source_summary(source->info), true);
        request_preview(state, source->path);
      }
      return 0;
    }
    case WM_APP_RESULT: {
      std::unique_ptr<hdrbridge::ConversionResult> owned(reinterpret_cast<hdrbridge::ConversionResult*>(lparam));
      const auto& result = *owned;
      const auto& v = result.verification;
      std::wostringstream line;
      line << HB_UI("PASS  ") << result.output_path.wstring() << L"  •  " << v.width << L"×" << v.height << L"  " << widen(v.pixel_format)
           << L"  •  " << result.output_bytes << HB_UI(" bytes  •  SHA-256 ") << widen(result.sha256);
      append_log(state, line.str());
      if (v.hdr_stats_measured) {
        std::wostringstream diagnostics;
        using hdrbridge::desktop::brightness_text;
        diagnostics << HB_UI("HDR NUMBERS  max channel ") << brightness_text(v.max_channel_nits, true) << HB_UI(" nit  •  max luminance ")
                    << brightness_text(v.max_luminance_nits, true) << L" nit  •  P99.9 " << brightness_text(v.percentile_99_9_nits, true)
                    << L" nit  •  P99.99 " << brightness_text(v.percentile_99_99_nits, true);
        if (v.chosen_target_peak_nits > 0)
          diagnostics << HB_UI(" nit  •  chosen peak ") << brightness_text(v.chosen_target_peak_nits, true);
        diagnostics << L" nit";
        append_log(state, diagnostics.str());
        if (!v.peak_choice_reason.empty()) append_log(state, HB_UI("PEAK REASON  ") + widen(v.peak_choice_reason));
      }
      if (v.hdr_capacity_max > 0.0 || !v.reconstruction_space.empty()) {
        std::wostringstream reconstruction;
        reconstruction.setf(std::ios::fixed); reconstruction.precision(6);
        if (v.hdr_capacity_max > 0)
          reconstruction << HB_UI("GAIN MAP  capacity ") << v.hdr_capacity_max << HB_UI("×  •  linear RMSE ");
        else
          reconstruction << (result.mode == "heif-pq10" ? L"HIF  " : L"AVIF  ") << ui::mark_known(widen(v.reconstruction_space)) << L" RMSE ";
        if (v.reconstruction_space.empty()) reconstruction << L"N/A";
        else reconstruction << v.reconstruction_rmse << HB_UI("  •  max abs error ") << v.reconstruction_max_abs_error;
        append_log(state, reconstruction.str());
      }
      const auto& timing = result.timings;
      std::wostringstream performance;
      performance.setf(std::ios::fixed); performance.precision(1);
      performance << HB_UI("TIMING ms  decode ") << timing.decode_ms
                  << HB_UI(" • orientation ") << timing.orientation_ms
                  << HB_UI(" • color ") << timing.color_conversion_ms
                  << HB_UI(" • gain map ") << timing.gain_map_ms
                  << HB_UI(" • encode ") << timing.encode_ms
                  << HB_UI(" • verify ") << timing.verification_ms
                  << HB_UI(" • total ") << timing.total_ms
                  << (timing.canonical_cache_hit ? HB_UI(" • canonical cache HIT") : HB_UI(" • canonical cache MISS"));
      append_log(state, performance.str());
      return 0;
    }
    case WM_APP_ERROR: {
      std::unique_ptr<std::wstring> error(reinterpret_cast<std::wstring*>(lparam));
      set_running(state, false);
      const bool cancelled = state->cancel.load();
      if (cancelled) {
        for (auto& task : state->conversion_tasks) {
          if (task.status == QueueStatus::running) {
            task.status = QueueStatus::failed;
            task.reason = L"Interrupted";
          }
        }
        sync_task_list(state);
      }
      KillTimer(window, kProgressResetTimer);
      SendMessageW(state->progress, PBM_SETPOS, 0, 0);
      ShowWindow(state->progress, SW_HIDE);
      RECT client{};
      GetClientRect(window, &client);
      layout(state, client.right, client.bottom);
      ui::set_text(state->status, cancelled ? HB_UI("Cancelled") : HB_UI("Conversion failed"));
      append_log(state, (cancelled ? HB_UI("CANCELLED  ") : HB_UI("ERROR  ")) + *error);
      if (!cancelled) ui::message_box(window, error->c_str(), HB_UI("HDR Bridge conversion error"), MB_OK | MB_ICONERROR);
      return 0;
    }
    case WM_TIMER:
      if (wparam == kSetupTimer && state->setup_process) {
        if (WaitForSingleObject(state->setup_process.get(), 0) != WAIT_TIMEOUT) {
          KillTimer(window, kSetupTimer);
          state->setup_process.reset();
          state->setup_ready.reset();
          log_update_ready(state);
          EnableWindow(window, TRUE);
          SetForegroundWindow(window);
        } else if (!state->running && WaitForSingleObject(state->setup_ready.get(), 0) == WAIT_OBJECT_0) {
          if (!close_update_peers(state->install_dir)) {
            ResetEvent(state->setup_ready.get());
            return 0;
          }
          KillTimer(window, kSetupTimer);
          SendMessageW(window, WM_CLOSE, 0, 0);
        }
        return 0;
      }
      if (wparam == kActivityTimer) {
        const int target = state->activity_collapsed ? 0 : 90;
        state->activity_angle += std::clamp(target - state->activity_angle, -12, 12);
        if (state->activity_angle == target) KillTimer(window, kActivityTimer);
        InvalidateRect(state->activity_toggle, nullptr, FALSE);
        return 0;
      }
      if (wparam == kProgressResetTimer) {
        KillTimer(window, kProgressResetTimer);
        SendMessageW(state->progress, PBM_SETPOS, 0, 0);
        ShowWindow(state->progress, SW_HIDE);
        RECT cr{}; GetClientRect(window, &cr);
        layout(state, cr.right, cr.bottom);
        return 0;
      }
      if (wparam == kUpdateCheckTimer) {
        KillTimer(window, kUpdateCheckTimer);
        start_update_check(state, false);
        return 0;
      }
      break;
    case WM_THEMECHANGED:
    case WM_SETTINGCHANGE:
      apply_theme(state);
      break;
    case WM_APP_SPLITTER_MOVE: {
      POINT point{GET_X_LPARAM(lparam), GET_Y_LPARAM(lparam)};
      RECT rect{};
      GetClientRect(window, &rect);
      if (wparam == 1 && !state->preview_enabled) {
        state->right_panel_width = rect.right - point.x - 40;
      } else if (wparam == 1 || wparam == 4) {
        const bool left = wparam == 1;
        const UINT dpi = GetDpiForWindow(window);
        const int minimum = left ? min_files_width(dpi) : min_export_width;
        int available = rect.right - 72 - min_preview_width(dpi);
        HWND opposite = left ? state->tasks : state->queue;
        if (GetWindowLongPtrW(opposite, GWL_STYLE) & WS_VISIBLE) {
          RECT bounds{};
          GetWindowRect(opposite, &bounds);
          int& other = left ? state->tri_right_width : state->tri_left_width;
          other = bounds.right - bounds.left;
          available -= other + 24;
        }
        int& requested = left ? state->tri_left_width : state->tri_right_width;
        const int desired = left ? point.x - 32 : rect.right - point.x - 40;
        requested = std::clamp(desired, minimum, std::max(minimum, available));
      } else if (wparam == 2) {
        state->activity_panel_height = std::max(160L, rect.bottom - point.y);
      } else {
        RECT queue{};
        GetWindowRect(state->queue, &queue);
        MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&queue), 2);
        state->files_panel_height = point.y - queue.top - 37;
      }
      layout(state, rect.right, rect.bottom);
      return 0;
    }
    case WM_APP_SPLITTER_END:
      save_layout(state);
      return 0;
    case WM_APP_OPEN_SOURCE: {
      std::unique_ptr<std::filesystem::path> path(reinterpret_cast<std::filesystem::path*>(lparam));
      add_sources(state, {*path});
      return 0;
    }
    case WM_APP_QUEUE_SELECT_ALL: {
      refresh_convert_button(state);
      if (state->input.empty() && !state->inputs.empty()) {
        std::optional<size_t> candidate;
        for (size_t index = 0; index < state->inputs.size(); ++index) {
          const bool failed = index < state->input_statuses.size() &&
              state->input_statuses[index].status == QueueStatus::failed;
          if (failed) continue;
          if (index < state->input_infos.size() && state->input_infos[index]) {
            candidate = index;
            break;
          }
          if (!candidate) candidate = index;
        }
        if (candidate) {
          state->files_view.select(static_cast<int>(*candidate), false, true);
          load_source(state, state->inputs[*candidate]);
        }
      }
      return 0;
    }
    case WM_CLOSE:
      if (state->running) {
        state->cancel.store(true);
        ui::message_box(window, HB_UI("Cancellation requested. Close HDR Bridge after the conversion worker stops."), L"HDR Bridge", MB_OK | MB_ICONINFORMATION);
        return 0;
      }
      cancel_preview(state);
      ShowWindow(window, SW_HIDE);
      DestroyWindow(window);
      return 0;
    case WM_DESTROY:
      save_layout(state);
      if (state->preview_cancel) state->preview_cancel->store(true);
      state->preview_worker.shutdown();
      state->files_view.detach();
      state->tasks_view.detach();
      for (HWND panel : {state->inspector, state->log,
                         state->base_name, state->name_suffix}) {
        RemoveWindowSubclass(panel, panel_frame, 1);
      }
      RemoveWindowSubclass(state->vertical_splitter, splitter_subclass, 1);
      RemoveWindowSubclass(state->horizontal_splitter, splitter_subclass, 1);
      RemoveWindowSubclass(state->files_splitter, splitter_subclass, 1);
      RemoveWindowSubclass(state->right_splitter, splitter_subclass, 1);
      for (HWND label : {state->title, state->version, state->queue_label,
                         state->look_label, state->luma_summary,
                         state->output_label, state->inspector_label,
                         state->tasks_label,
                         state->source_path, state->quality_value,
                         state->folder_path, state->status, state->output_path}) {
        RemoveWindowSubclass(label, mixed_static_subclass, 1);
      }
      for (HWND combo : {state->format, state->gamut, state->transfer,
                         state->representation, state->gainmap_resolution,
                         state->gainmap_channels, state->depth, state->chroma,
                         state->tiff_compression, state->gainmap_export_format,
                         state->collision}) {
        RemoveWindowSubclass(combo, combo_mixed_subclass, 1);
      }
      for (HWND rich : {state->inspector, state->log, state->base_name, state->name_suffix}) {
        RemoveWindowSubclass(rich, rich_edit_subclass, 1);
      }
      if (state->font) DeleteObject(state->font);
      if (state->cjk_font) DeleteObject(state->cjk_font);
      if (state->small_font) DeleteObject(state->small_font);
      if (state->small_cjk_font) DeleteObject(state->small_cjk_font);
      if (state->title_font) DeleteObject(state->title_font);
      if (state->version_font) DeleteObject(state->version_font);
      if (state->background_brush) DeleteObject(state->background_brush);
      if (state->surface_brush) DeleteObject(state->surface_brush);
      delete state;
      SetWindowLongPtrW(window, GWLP_USERDATA, 0);
      PostQuitMessage(0);
      return 0;
    case WM_CTLCOLORSTATIC: {
      const auto dc = reinterpret_cast<HDC>(wparam);
      const auto control = reinterpret_cast<HWND>(lparam);
      SetBkMode(dc, TRANSPARENT);
      if (control == state->vertical_splitter || control == state->right_splitter ||
          control == state->horizontal_splitter || control == state->files_splitter) {
        return reinterpret_cast<LRESULT>(state->surface_brush);
      }
      const bool primary = control == state->title || control == state->queue_label ||
                           control == state->look_label ||
                           control == state->output_label ||
                           control == state->inspector_label ||
                           control == state->status;
      SetTextColor(dc, primary ? state->text_color : state->muted_text_color);
      return reinterpret_cast<LRESULT>(state->background_brush);
    }
    case WM_CTLCOLOREDIT:
      if (buffered_combo_field(lparam)) return reinterpret_cast<LRESULT>(GetStockObject(NULL_BRUSH));
      [[fallthrough]];
    case WM_CTLCOLORLISTBOX: {
      const auto dc = reinterpret_cast<HDC>(wparam);
      SetBkColor(dc, state->surface_color);
      SetTextColor(dc, state->text_color);
      return reinterpret_cast<LRESULT>(state->surface_brush);
    }
    case WM_CTLCOLORBTN: {
      const auto dc = reinterpret_cast<HDC>(wparam);
      SetBkMode(dc, TRANSPARENT);
      SetTextColor(dc, state->text_color);
      return reinterpret_cast<LRESULT>(state->background_brush);
    }
    case WM_ERASEBKGND: {
      RECT rect{}; GetClientRect(window, &rect);
      FillRect(reinterpret_cast<HDC>(wparam), &rect, state->background_brush);
      return 1;
    }
  }
  return DefWindowProcW(window, message, wparam, lparam);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR command_line, int show) {
  const HRESULT com_result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED |
                                                      COINIT_DISABLE_OLE1DDE);
  if (FAILED(com_result)) return 1;
  const bool launched_by_setup = std::wstring_view(command_line) == L"--post-install";
  if (launched_by_setup && hdrbridge::app_update::relaunch_from_explorer_if_elevated()) {
    CoUninitialize();
    return 0;
  }
  INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES | ICC_PROGRESS_CLASS | ICC_BAR_CLASSES};
  InitCommonControlsEx(&controls);
  WNDCLASSEXW cls{sizeof(cls)};
  cls.style = CS_HREDRAW | CS_VREDRAW;
  cls.lpfnWndProc = window_proc;
  cls.hInstance = instance;
  cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  cls.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
  cls.lpszClassName = kWindowClass;
  cls.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(101));
  if (!cls.hIcon) cls.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
  cls.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(101),
      IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
  if (!cls.hIconSm) cls.hIconSm = cls.hIcon;
  if (!RegisterClassExW(&cls)) {
    CoUninitialize();
    return 1;
  }
  HWND window = CreateWindowExW(0, kWindowClass, L"HDR Bridge",
      WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 1792, 1024,
      nullptr, nullptr, instance, nullptr);
  if (!window) {
    CoUninitialize();
    return 1;
  }
  restore_window_bounds(window);
  ShowWindow(window, show);
  UpdateWindow(window);
  int argument_count = 0;
  LPWSTR* arguments = CommandLineToArgvW(GetCommandLineW(), &argument_count);
  if (!launched_by_setup && arguments && argument_count > 1) {
    PostMessageW(window, WM_APP_OPEN_SOURCE, 0,
                 reinterpret_cast<LPARAM>(new std::filesystem::path(arguments[1])));
  }
  if (arguments) LocalFree(arguments);
  MSG message{};
  while (GetMessageW(&message, nullptr, 0, 0) > 0) {
    // Blank areas and owner-drawn controls need not take keyboard focus.
    if (message.message == WM_LBUTTONDOWN || message.message == WM_RBUTTONDOWN ||
        message.message == WM_MBUTTONDOWN || message.message == WM_MOUSEWHEEL) {
      auto* main_state = reinterpret_cast<AppState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
      if (main_state && main_state->edit_workbench)
        main_state->edit_workbench->commit_value_if_outside(message.hwnd);
    }
    if (message.message == WM_KEYDOWN && message.wParam == VK_F11 &&
        GetAncestor(message.hwnd, GA_ROOT) == window &&
        !(GetKeyState(VK_CONTROL) & 0x8000) && !(GetKeyState(VK_SHIFT) & 0x8000)) {
      auto* main_state = reinterpret_cast<AppState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
      if (main_state && main_state->preview_enabled) {
        if (!(message.lParam & (1L << 30))) toggle_preview_fullscreen(main_state);
        continue;
      }
    }
    if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE &&
        GetAncestor(message.hwnd, GA_ROOT) == window && !(message.lParam & (1L << 30))) {
      auto* main_state = reinterpret_cast<AppState*>(GetWindowLongPtrW(window, GWLP_USERDATA));
      wchar_t focus_class[64]{};
      GetClassNameW(message.hwnd, focus_class, 64);
      const bool local_escape = _wcsicmp(focus_class, L"Edit") == 0 ||
          (_wcsicmp(focus_class, WC_COMBOBOXW) == 0 && SendMessageW(message.hwnd, CB_GETDROPPEDSTATE, 0, 0));
      if (main_state && main_state->preview_fullscreen && !local_escape) {
        toggle_preview_fullscreen(main_state);
        continue;
      }
      if (main_state && !local_escape && main_state->edit_workbench &&
          main_state->edit_workbench->unpin_probe()) continue;
    }
    if(message.message==WM_KEYDOWN && message.wParam==VK_ESCAPE) {
      auto root=GetAncestor(message.hwnd,GA_ROOT);
      if(GetPropW(root,L"FramePopup")) { DestroyWindow(root); continue; }
    }
    TranslateMessage(&message);
    DispatchMessageW(&message);
  }
  const int exit_code = static_cast<int>(message.wParam);
  CoUninitialize();
  return exit_code;
}
