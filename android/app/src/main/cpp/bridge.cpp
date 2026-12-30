#include <jni.h>
#include <android/native_window_jni.h>
#include <atomic>
#include <codecvt>
#include <locale>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <nlohmann/json.hpp>
#include "hdrbridge_core.h"
#include "hdrbridge_version.h"
#include "hdr_preview.h"
#include "picker_bitmap.h"
#include "photo_frame/caption_glyph.h"
#include "photo_frame/frame_exif.h"
#include "canonical/input.h"
#include "codecs/jpeg_probe.h"
#include "codecs/heif_helpers.h"
#include "codecs/tiff.h"
#include <fstream>

namespace {
JavaVM* glyph_vm = nullptr;
jclass glyph_class = nullptr;
jmethodID glyph_method = nullptr;
std::mutex operation_mutex;
std::atomic_bool cancelled{false};

std::mutex picker_mutex;
std::map<jlong, std::atomic_bool*> picker_requests;
struct PickerRequest {
  jlong id;
  std::atomic_bool cancel{false};
  explicit PickerRequest(jlong key) : id(key) {
    std::lock_guard lock(picker_mutex);
    picker_requests.emplace(id, &cancel);
  }
  ~PickerRequest() {
    std::lock_guard lock(picker_mutex);
    picker_requests.erase(id);
  }
};

std::string str(JNIEnv* env, jstring value) {
  if (!value) throw std::invalid_argument("A required string is null");
  const jchar* chars = env->GetStringChars(value, nullptr);
  if (!chars) throw std::runtime_error("Unable to read string");
  std::u16string utf16(reinterpret_cast<const char16_t*>(chars), env->GetStringLength(value));
  env->ReleaseStringChars(value, chars);
  return std::wstring_convert<std::codecvt_utf8_utf16<char16_t>, char16_t>{}.to_bytes(utf16);
}
jstring java_string(JNIEnv* env, const std::string& value) {
  const auto utf16 = std::wstring_convert<std::codecvt_utf8_utf16<char16_t>, char16_t>{}.from_bytes(value);
  return env->NewString(reinterpret_cast<const jchar*>(utf16.data()), static_cast<jsize>(utf16.size()));
}
void fail(JNIEnv* env, const char* message) noexcept {
  if (env->ExceptionCheck()) return;
  jclass cls = env->FindClass("java/lang/RuntimeException");
  if (!cls) return;
  try {
    jmethodID ctor = env->GetMethodID(cls, "<init>", "(Ljava/lang/String;)V");
    jstring text = ctor ? java_string(env, message) : nullptr;
    if (ctor && text) {
      auto exception = static_cast<jthrowable>(env->NewObject(cls, ctor, text));
      if (exception) { env->Throw(exception); env->DeleteLocalRef(exception); }
    }
    if (text) env->DeleteLocalRef(text);
  } catch (...) {
    if (!env->ExceptionCheck()) env->ThrowNew(cls, "Native operation failed");
  }
  env->DeleteLocalRef(cls);
}
template <typename T> void read(const nlohmann::json& j, const char* key, T& value) {
  if (j.contains(key)) value = j.at(key).get<T>();
}
hdrbridge::DecodeOptions decode_options(int code) {
  const int gamut = code & 255, transfer = (code >> 8) & 255;
  if (code < 0 || code > 0x1ffff || gamut >= static_cast<int>(hdrbridge::InputGamut::count) ||
      transfer >= static_cast<int>(hdrbridge::InputTransfer::count))
    throw std::invalid_argument("Invalid input color selection");
  return {{static_cast<hdrbridge::InputGamut>(gamut), static_cast<hdrbridge::InputTransfer>(transfer)},
          code & 0x10000 ? hdrbridge::WorkingFormat::linear_fp32 : hdrbridge::WorkingFormat::pq16};
}

template<class T, size_t N>
jobjectArray input_names(JNIEnv* env, const T (&items)[N]) {
  auto cls = env->FindClass("java/lang/String");
  if (!cls) return nullptr;
  auto result = env->NewObjectArray(static_cast<jsize>(N), cls, nullptr);
  env->DeleteLocalRef(cls);
  if (!result) return nullptr;
  for (size_t i = 0; i < N; ++i) {
    auto name = env->NewStringUTF(items[i].name);
    if (!name) return nullptr;
    env->SetObjectArrayElement(result, static_cast<jsize>(i), name);
    env->DeleteLocalRef(name);
    if (env->ExceptionCheck()) return nullptr;
  }
  return result;
}

hdrbridge::ConversionOptions options_from_json(const std::string& input) {
  const auto j = nlohmann::json::parse(input);
  if (!j.is_object()) throw std::invalid_argument("Options must be a JSON object");
  hdrbridge::ConversionOptions o;
  o.decode = decode_options(j.value("decode", 0));
#define OPTION(name) read(j, #name, o.name)
  OPTION(bit_depth); OPTION(gainmap_bit_depth); OPTION(chroma);
  OPTION(mode); OPTION(lossless); OPTION(image_quality); OPTION(effort);
  OPTION(base_quality); OPTION(gainmap_quality); OPTION(gainmap_scale);
  OPTION(preserve_sdr_base); OPTION(reinhard_base);
  OPTION(multi_channel_gainmap); OPTION(output_gamut);
  OPTION(output_representation); OPTION(output_transfer); OPTION(embed_hdr_icc);
  OPTION(png_icc_name_override); OPTION(png_compression_level);
  OPTION(exr_float); OPTION(exr_compressed); OPTION(exr_compression_level);
  OPTION(tiff_compression_level); OPTION(tiff_compressed); OPTION(diagnostic_icc_only);
  OPTION(diagnostic_icc_profile_path); OPTION(diagnostic_tiff_metadata_source);
  OPTION(diagnostic_windows_compatible_icc); OPTION(copy_exif); OPTION(copy_xmp);
  OPTION(overwrite); OPTION(gainmap_export_format);
  OPTION(frame_format); OPTION(frame_font_path); OPTION(frame_logo_path);
  OPTION(frame_style); OPTION(frame_background); OPTION(frame_camera); OPTION(frame_parameters);
  OPTION(frame_caption1); OPTION(frame_caption2);
  OPTION(photo_frame); OPTION(luma_mode); OPTION(luma_target_nits);
  OPTION(luma_multiplier); OPTION(luma_midtone_follow); OPTION(luma_color_boost);
#undef OPTION
  return o;
}
struct Callback {
  JavaVM* vm = nullptr;
  jobject ref = nullptr;
  jmethodID method = nullptr;
  Callback(JNIEnv* env, jobject object) {
    if (!object) return;
    env->GetJavaVM(&vm);
    ref = env->NewGlobalRef(object);
    if (!ref) throw std::runtime_error("Unable to retain progress callback");
    jclass cls = env->GetObjectClass(object);
    if (cls) {
      method = env->GetMethodID(cls, "onProgress", "(ILjava/lang/String;)V");
      env->DeleteLocalRef(cls);
    }
    if (!method) { env->DeleteGlobalRef(ref); ref = nullptr; throw std::runtime_error("Invalid progress callback"); }
  }
  ~Callback() {
    if (!ref) return;
    JNIEnv* env = nullptr;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_OK) env->DeleteGlobalRef(ref);
  }
  void call(int percent, const std::string& message) const {
    if (!ref) return;
    JNIEnv* env = nullptr;
    bool attached = false;
    if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) {
      if (vm->AttachCurrentThread(&env, nullptr) != JNI_OK) { cancelled.store(true); return; }
      attached = true;
    }
    jstring text = nullptr;
    try { text = java_string(env, message); } catch (...) { cancelled.store(true); }
    if (text) { env->CallVoidMethod(ref, method, percent, text); env->DeleteLocalRef(text); }
    if (env->ExceptionCheck()) { env->ExceptionClear(); cancelled.store(true); }
    if (attached) vm->DetachCurrentThread();
  }
};
}
extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
  JNIEnv* env = nullptr;
  if (vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
  auto cls = env->FindClass("org/hdrbridge/NativeBridge");
  if (!cls) return JNI_ERR;
  glyph_method = env->GetStaticMethodID(cls, "captionGlyph", "(IF)[I");
  if (!glyph_method) return JNI_ERR;
  glyph_class = static_cast<jclass>(env->NewGlobalRef(cls));
  if (!glyph_class) return JNI_ERR;
  glyph_vm = vm;
  return JNI_VERSION_1_6;
}

hdrbridge::detail::CaptionGlyph hdrbridge::detail::system_caption_glyph(int codepoint, float em) {
  JNIEnv* env = nullptr;
  if (!glyph_vm) return {};
  const bool attach = glyph_vm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) != JNI_OK;
  if (attach && glyph_vm->AttachCurrentThread(&env, nullptr) != JNI_OK) return {};
  struct ThreadScope {
    bool attached;
    ~ThreadScope() { if (attached) glyph_vm->DetachCurrentThread(); }
  } scope{attach};

  auto data = static_cast<jintArray>(env->CallStaticObjectMethod(glyph_class, glyph_method, codepoint, em));
  if (env->ExceptionCheck()) {
    env->ExceptionClear();
    return {};
  }
  if (!data) return {};
  const auto n = env->GetArrayLength(data);
  std::vector<jint> pixels(n);
  env->GetIntArrayRegion(data, 0, n, pixels.data());
  env->DeleteLocalRef(data);
  if (n < 5 || int64_t(pixels[3]) * pixels[4] != n - 5) return {};
  CaptionGlyph glyph{pixels[0] / 64.f, pixels[1], pixels[2], pixels[3], pixels[4], {}};
  glyph.alpha.resize(n - 5);
  for (int i = 5; i < n; ++i) glyph.alpha[i - 5] = uint32_t(pixels[i]) >> 24;
  return glyph;
}

extern "C" JNIEXPORT jstring JNICALL Java_org_hdrbridge_NativeBridge_nativeVersion(JNIEnv* env, jclass) {
  return env->NewStringUTF(HDRBRIDGE_VERSION_STRING);
}
extern "C" JNIEXPORT jobjectArray JNICALL Java_org_hdrbridge_NativeBridge_inputPresets(JNIEnv* env, jclass) {
  return input_names(env, hdrbridge::input_presets);
}
extern "C" JNIEXPORT jobjectArray JNICALL Java_org_hdrbridge_NativeBridge_inputGamuts(JNIEnv* env, jclass) {
  return input_names(env, hdrbridge::input_gamuts);
}
extern "C" JNIEXPORT jobjectArray JNICALL Java_org_hdrbridge_NativeBridge_inputTransfers(JNIEnv* env, jclass) {
  return input_names(env, hdrbridge::input_transfers);
}
extern "C" JNIEXPORT jintArray JNICALL Java_org_hdrbridge_NativeBridge_inputPresetCodes(JNIEnv* env, jclass) {
  static_assert(std::size(hdrbridge::input_gamuts) <= 256 && std::size(hdrbridge::input_transfers) <= 256);
  constexpr jsize count = std::size(hdrbridge::input_presets);
  jint codes[count];
  for (jsize i = 0; i < count; ++i) {
    auto color = hdrbridge::input_presets[i].color;
    codes[i] = static_cast<int>(color.gamut) | (static_cast<int>(color.transfer) << 8);
  }
  auto result = env->NewIntArray(count);
  if (result) env->SetIntArrayRegion(result, 0, count, codes);
  return result;
}
extern "C" JNIEXPORT jboolean JNICALL Java_org_hdrbridge_NativeBridge_hasImageHeader(
    JNIEnv* env, jclass, jbyteArray header, jint length) {
  uint8_t bytes[256];
  if (!header || length <= 0 || length > static_cast<jint>(sizeof(bytes)) ||
      length > env->GetArrayLength(header)) return JNI_FALSE;
  env->GetByteArrayRegion(header, 0, length, reinterpret_cast<jbyte*>(bytes));
  if (env->ExceptionCheck()) return JNI_FALSE;
  try { return !hdrbridge::detail::sniff_input_header(bytes, length).empty(); }
  catch (const std::exception&) { return JNI_FALSE; }
}
// Called only for an open details sheet. Avoid a second pixel decode just for camera tags.
extern "C" JNIEXPORT jstring JNICALL Java_org_hdrbridge_NativeBridge_captureInfo(JNIEnv* env, jclass, jstring file) {
  using namespace hdrbridge;
  try {
    const auto path = str(env, file);
    const auto fmt = detail::sniff_input_format(path);
    std::vector<uint8_t> exif, xmp;
    if (fmt == "jpeg") {
      std::ifstream input(path, std::ios::binary);
      std::vector<char> head(1024 * 1024);
      input.read(head.data(), head.size());
      auto meta = jpeg::inspect(head.data(), input.gcount(), jpeg::ordinary_xmp);
      exif = std::move(meta.exif);
      xmp = std::move(meta.xmp);
    } else if (fmt == "heif" || fmt == "avif") {
      detail::ContextPtr context(heif_context_alloc());
      if (!context) return nullptr;
      detail::require_heif(heif_context_read_from_file(context.get(), path.c_str(), nullptr), "open");
      heif_image_handle* handle = nullptr;
      detail::require_heif(heif_context_get_primary_image_handle(context.get(), &handle), "primary");
      detail::HandlePtr primary(handle);
      SourceInfo info;
      detail::load_heif_metadata(primary.get(), info, &exif, &xmp);
    } else if (fmt == "tiff") {
      detail::inspect_tiff_metadata(path, &exif);
    } else return nullptr;
    const auto fields = frame_exif::caption_fields(exif, xmp);
    auto result = nlohmann::json::object();
    for (const char* key : {"Make","Model","LensModel","DateTimeOriginal","FocalLength",
                            "FocalLengthIn35mmFormat","FNumber","ISO","ExposureTime"}) {
      auto it = fields.find(key);
      if (it != fields.end() && it->is_string() && it->get_ref<const std::string&>().size() <= 512)
        result[key] = *it;
    }
    return java_string(env, result.dump(-1, ' ', false, nlohmann::json::error_handler_t::replace));
  } catch (...) { return nullptr; }
}

extern "C" JNIEXPORT jstring JNICALL Java_org_hdrbridge_NativeBridge_inspectWithColor(JNIEnv* env, jclass, jstring path, jint code) {
  try { std::lock_guard<std::mutex> lock(operation_mutex); return java_string(env, hdrbridge::to_json(hdrbridge::inspect(str(env, path), decode_options(code)))); }
  catch (const std::exception& e) { fail(env, e.what()); return nullptr; }
  catch (...) { fail(env, "Unknown native error"); return nullptr; }
}
extern "C" JNIEXPORT jstring JNICALL Java_org_hdrbridge_NativeBridge_convert(JNIEnv* env, jclass, jstring source, jstring output, jstring json, jobject callback) {
  try {
    std::lock_guard<std::mutex> lock(operation_mutex);
    const auto input = str(env, source), destination = str(env, output);
    const auto options = options_from_json(str(env, json));
    Callback cb(env, callback);
    auto result = hdrbridge::convert(input, destination, options, [&cb](int p, const std::string& m) { cb.call(p, m); }, &cancelled);
    return java_string(env, hdrbridge::to_json(result));
  } catch (const std::exception& e) { fail(env, e.what()); return nullptr; }
  catch (...) { fail(env, "Unknown native error"); return nullptr; }
}
extern "C" JNIEXPORT void JNICALL Java_org_hdrbridge_NativeBridge_resetCancel(JNIEnv*, jclass) { cancelled.store(false); }
extern "C" JNIEXPORT void JNICALL Java_org_hdrbridge_NativeBridge_cancelPicker(JNIEnv*, jclass, jlong id) {
  std::lock_guard lock(picker_mutex);
  auto it = picker_requests.find(id);
  if (it != picker_requests.end()) it->second->store(true);
}
namespace {
jobject picker_result(JNIEnv* env, jclass cls, hdrbridge::android_preview::PickerBitmap& image) {
  auto create = env->GetStaticMethodID(cls, "makePickerBitmap",
      "(IIFLjava/nio/ByteBuffer;Ljava/nio/ByteBuffer;)Landroid/graphics/Bitmap;");
  if (!create) return nullptr;
  auto base = env->NewDirectByteBuffer(image.base.data(), image.base.size());
  if (!base) return nullptr;
  jobject gain = nullptr;
  if (image.peak > 1.001f) {
    gain = env->NewDirectByteBuffer(image.gain.data(), image.gain.size());
    if (!gain) return nullptr;
  }
  return env->CallStaticObjectMethod(cls, create, image.width, image.height, image.peak, base, gain);
}
}  // namespace

extern "C" JNIEXPORT jobject JNICALL
Java_org_hdrbridge_NativeBridge_pickerBitmap(JNIEnv* env, jclass cls, jstring path, jint edge,
                                            jboolean hdr, jboolean tile, jlong id) {
  try {
    PickerRequest request(id);
    auto image = hdrbridge::android_preview::picker_bitmap(str(env, path), edge, hdr, tile, &request.cancel);
    if (request.cancel.load()) return nullptr;
    return picker_result(env, cls, image);
  } catch (const std::exception& e) { fail(env, e.what()); }
  catch (...) { fail(env, "Cannot decode thumbnail"); }
  return nullptr;
}

extern "C" JNIEXPORT jlong JNICALL
Java_org_hdrbridge_NativeBridge_pickerOpen(JNIEnv* env, jclass, jstring path, jintArray size, jlong id) {
  try {
    PickerRequest request(id);
    hdrbridge::android_preview::PickerWorkers workers(4);
    auto image = std::make_unique<hdrbridge::detail::DecodedImage>(
        hdrbridge::detail::decode_input_uncached(str(env, path), {}, &request.cancel));
    if (request.cancel.load() || !image->has_pixels()) return 0;
    jint dims[] = {jint(image->info.width), jint(image->info.height)};
    env->SetIntArrayRegion(size, 0, 2, dims);
    if (!env->ExceptionCheck()) return reinterpret_cast<jlong>(image.release());
  } catch (const std::exception& e) { fail(env, e.what()); }
  catch (...) { fail(env, "Cannot open full image"); }
  return 0;
}

extern "C" JNIEXPORT jobject JNICALL
Java_org_hdrbridge_NativeBridge_pickerRegion(JNIEnv* env, jclass cls, jlong handle, jboolean hdr,
    jint x, jint y, jint width, jint height, jint ow, jint oh, jfloat peak, jlong id) {
  try {
    PickerRequest request(id);
    hdrbridge::android_preview::PickerWorkers workers(4);
    auto* image = reinterpret_cast<hdrbridge::detail::DecodedImage*>(handle);
    if (!image) return nullptr;
    auto pixels = hdrbridge::android_preview::picker_region(*image, hdr, x, y, width, height, ow, oh, &request.cancel);
    if (request.cancel.load()) return nullptr;
    // Match the overview's display headroom while panning through darker regions.
    if (!pixels.gain.empty() && peak > 1.001f) pixels.peak = peak;
    return picker_result(env, cls, pixels);
  } catch (const std::exception& e) { fail(env, e.what()); }
  catch (...) { fail(env, "Cannot render image detail"); }
  return nullptr;
}

extern "C" JNIEXPORT void JNICALL
Java_org_hdrbridge_NativeBridge_pickerClose(JNIEnv*, jclass, jlong handle) {
  delete reinterpret_cast<hdrbridge::detail::DecodedImage*>(handle);
}
extern "C" JNIEXPORT void JNICALL Java_org_hdrbridge_NativeBridge_cancel(JNIEnv*, jclass) { cancelled.store(true); }
extern "C" JNIEXPORT void JNICALL Java_org_hdrbridge_NativeBridge_clearCache(JNIEnv* env, jclass) {
  try { std::lock_guard<std::mutex> lock(operation_mutex); hdrbridge::clear_input_cache(); }
  catch (const std::exception& e) { fail(env, e.what()); }
  catch (...) { fail(env, "Unknown native error"); }
}

namespace {
using PreviewRenderer = hdrbridge::android_preview::Renderer;
PreviewRenderer* preview_renderer(jlong handle) {
  return reinterpret_cast<PreviewRenderer*>(handle);
}
}

extern "C" JNIEXPORT jint JNICALL
Java_org_hdrbridge_NativeBridge_previewMaxTextureSize(JNIEnv*, jclass) {
  try { return PreviewRenderer::maxTextureSize(); }
  catch (...) { return 0; }
}

extern "C" JNIEXPORT jlong JNICALL
Java_org_hdrbridge_NativeBridge_previewDecode(JNIEnv* env, jclass, jstring path, jint limit, jint code) {
  try {
    if (limit <= 0) throw std::invalid_argument("Invalid HDR preview texture limit");
    auto renderer = std::make_unique<PreviewRenderer>();
    std::string error;
    {
      std::lock_guard<std::mutex> lock(operation_mutex);
      if (!renderer->decode(str(env, path), static_cast<uint32_t>(limit), error, decode_options(code)))
        throw std::runtime_error(error.empty() ? "HDR preview decode failed" : error);
    }
    return reinterpret_cast<jlong>(renderer.release());
  } catch (const std::exception& e) { fail(env, e.what()); }
  catch (...) { fail(env, "HDR preview decode failed"); }
  return 0;
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_org_hdrbridge_NativeBridge_previewStats(JNIEnv* env, jclass, jlong handle) {
  const auto* renderer = preview_renderer(handle);
  if (!renderer) return nullptr;
  auto result = env->NewFloatArray(5);
  if (result) {
    const jfloat values[]{static_cast<float>(renderer->width()),
                          static_cast<float>(renderer->height()),
                          renderer->peakRatio(),
                          renderer->referenceNits(),
                          renderer->isSdr() ? 1.0f : 0.0f};
    env->SetFloatArrayRegion(result, 0, 5, values);
  }
  return result;
}

extern "C" JNIEXPORT jint JNICALL
Java_org_hdrbridge_NativeBridge_previewAttachSurface(JNIEnv* env, jclass, jlong handle, jobject surface) {
  auto* renderer = preview_renderer(handle);
  if (!renderer || !surface) return 0;
  ANativeWindow* window = ANativeWindow_fromSurface(env, surface);
  if (!window) return 0;
  std::string error;
  int mode = 0;
  try { mode = renderer->attach(window, error); }
  catch (...) { /* The activity retains its existing unsupported-preview flow. */ }
  ANativeWindow_release(window);
  return mode;
}

extern "C" JNIEXPORT jint JNICALL
Java_org_hdrbridge_NativeBridge_previewRender(JNIEnv*, jclass, jlong handle, jint width, jint height,
                                            jfloat scale, jfloat x, jfloat y, jfloat displayHeadroom,
                                            jint px, jint py, jfloat lensX, jfloat lensY, jfloat radius,
                                            jfloat density, jfloat opacity, jint top, jint right, jint bottom) {
  auto* renderer = preview_renderer(handle);
  if (!renderer) return static_cast<int>(hdrbridge::android_preview::FrameResult::Unavailable);
  try { return static_cast<int>(renderer->render(width, height, scale, x, y, displayHeadroom,
      {px, py, lensX, lensY, radius, density, opacity, top, right, bottom})); }
  catch (...) { return static_cast<int>(hdrbridge::android_preview::FrameResult::Unavailable); }
}

extern "C" JNIEXPORT void JNICALL
Java_org_hdrbridge_NativeBridge_previewDetachSurface(JNIEnv*, jclass, jlong handle) {
  if (auto* renderer = preview_renderer(handle)) renderer->detach();
}

extern "C" JNIEXPORT void JNICALL
Java_org_hdrbridge_NativeBridge_previewSetLuma(JNIEnv*, jclass, jlong handle,
                                               jint mode, jfloat targetNits, jfloat mult,
                                               jfloat bias, jfloat colorBoost, jint bypass) {
  if (auto* renderer = preview_renderer(handle)) {
    renderer->setLumaParams(mode, targetNits, mult, bias, colorBoost, bypass != 0);
  }
}

extern "C" JNIEXPORT void JNICALL
Java_org_hdrbridge_NativeBridge_previewProbe(JNIEnv* env, jclass, jlong handle, jint x, jint y, jfloatArray output) {
  auto* renderer = preview_renderer(handle);
  if (!renderer || !output || env->GetArrayLength(output) != 7) return;
  const auto result = renderer->probe(x, y);
  env->SetFloatArrayRegion(output, 0, 7, result.data());
}

extern "C" JNIEXPORT jboolean JNICALL
Java_org_hdrbridge_NativeBridge_previewScope(JNIEnv* env, jclass, jlong handle, jint resolution,
                                            jboolean wave, jintArray output) {
  auto* renderer = preview_renderer(handle);
  if (!renderer || !output) return JNI_FALSE;
  try {
    const auto* scope = renderer->updateScope(resolution, wave);
    if (!scope) return JNI_FALSE;
    const auto size = static_cast<jsize>(wave ? scope->waveform.size() : scope->histogram.size());
    if (env->GetArrayLength(output) != size) return JNI_FALSE;
    const jint* data = wave ? reinterpret_cast<const jint*>(scope->waveform.data()) : scope->histogram.data();
    env->SetIntArrayRegion(output, 0, size, data);
    return JNI_TRUE;
  } catch (...) { return JNI_FALSE; }
}

extern "C" JNIEXPORT jobjectArray JNICALL
Java_org_hdrbridge_NativeBridge_previewCaptions(JNIEnv* env, jclass, jlong handle) {
  const auto* renderer = preview_renderer(handle);
  jclass strClass = env->FindClass("java/lang/String");
  if (!strClass) return nullptr;
  jstring empty = java_string(env, "");
  jobjectArray arr = env->NewObjectArray(2, strClass, empty);
  if (empty) env->DeleteLocalRef(empty);
  env->DeleteLocalRef(strClass);
  if (!arr || !renderer) return arr;
  try {
    jstring c1 = java_string(env, renderer->frameCaption1());
    if (c1) { env->SetObjectArrayElement(arr, 0, c1); env->DeleteLocalRef(c1); }
    jstring c2 = java_string(env, renderer->frameCaption2());
    if (c2) { env->SetObjectArrayElement(arr, 1, c2); env->DeleteLocalRef(c2); }
  } catch (...) {
    if (env->ExceptionCheck()) env->ExceptionClear();
  }
  return arr;
}

extern "C" JNIEXPORT jfloat JNICALL
Java_org_hdrbridge_NativeBridge_previewFrameOptions(JNIEnv* env, jclass, jlong handle, jstring json) {
  if(auto* renderer=preview_renderer(handle)) return renderer->setFrameOptions(options_from_json(str(env,json)));
  return 1.f;
}

extern "C" JNIEXPORT void JNICALL
Java_org_hdrbridge_NativeBridge_previewSetFrame(JNIEnv*, jclass, jlong handle, jint enabled) {
  if (auto* renderer = preview_renderer(handle)) renderer->setFrameEnabled(enabled != 0);
}

extern "C" JNIEXPORT void JNICALL
Java_org_hdrbridge_NativeBridge_previewSetFrameAssets(JNIEnv* env, jclass, jlong handle,
                                                      jstring fontPath, jstring logoDir) {
  if (auto* renderer = preview_renderer(handle)) {
    renderer->setFrameAssets(fontPath ? str(env, fontPath) : std::string{},
                             logoDir ? str(env, logoDir) : std::string{});
  }
}

extern "C" JNIEXPORT void JNICALL
Java_org_hdrbridge_NativeBridge_previewDestroy(JNIEnv*, jclass, jlong handle) {
  delete preview_renderer(handle);
}
