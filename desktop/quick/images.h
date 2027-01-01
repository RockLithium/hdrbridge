#pragma once

#include "canonical/input.h"
#include "color/scrgb.h"
#include "image/resize.h"
#include "hdr_preview_tiles.h"
#include <QVector4D>
#include <QMutex>
#include <QSet>
#include <QScopeGuard>
#include <QQuickImageProvider>
#include <QQuickWindow>
#include <QSGTexture>
#include <QThreadPool>
#include <rhi/qrhi.h>
#include <rhi/qrhi_platform.h>
#include "mipmap.h"
#include <memory>

namespace quick {
inline hdrbridge::InputColor inputColor(int preset) {
    using namespace hdrbridge;
    if(unsigned(preset)<std::size(input_presets))return input_presets[preset].color;
    if(preset>=1000) {
        const int g=(preset-1000)/100, t=(preset-1000)%100;
        if(unsigned(g)<std::size(input_gamuts)&&unsigned(t)<std::size(input_transfers))
            return {InputGamut(g),InputTransfer(t)};
    }
    return {};
}
using Pixels = std::shared_ptr<hdrbridge::PreviewImage>;

inline auto previewTiles(const Pixels& p) {
    // Keep each upload within both the D3D11 edge limit and Qt's signed byte count.
    const bool split=std::max(p->width,p->height)>16384 ||
        uint64_t(p->width)*p->height*(p->linear_fp32?16:8)>INT_MAX;
    return hdrbridge::preview::texture_tiles(p->width,p->height,split?8192:16384,16);
}

inline const char* pixelData(const Pixels& p) {
    return p->linear_fp32?reinterpret_cast<const char*>(p->rgba_fp32.data()):
        reinterpret_cast<const char*>(p->rgba_fp16.data());
}

// Keep the source linear all the way to the scene graph, including values outside [0, 1].
class FloatTexture final : public QSGTexture {
    // Only the scene-graph thread accesses this list. A scope dispatch borrows
    // level zero while the QSGTexture is alive, without pinning evicted images.
    struct LevelZero {
        std::weak_ptr<hdrbridge::PreviewImage> owner;
        QRect region;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
    };
    inline static thread_local std::vector<std::weak_ptr<LevelZero>> available;
    std::shared_ptr<LevelZero> level;
    void publish() {
        std::erase_if(available,[](const auto& item){return item.expired();});
        level=std::make_shared<LevelZero>();
        level->owner=pending;
        level->region=region;
        level->texture=reinterpret_cast<ID3D11Texture2D*>(texture->nativeTexture().object);
        available.push_back(level);
    }
    Pixels pending;
    QRect region;
    bool full;
    std::unique_ptr<QRhiTexture> texture;
public:
    FloatTexture(Pixels p,QRect rect,bool preview) : pending(std::move(p)), region(rect), full(preview) {}
    static Microsoft::WRL::ComPtr<ID3D11Texture2D> source(const Pixels& p,const hdrbridge::preview::Tile& tile) {
        const QRect area(tile.x.sample_offset,tile.y.sample_offset,tile.x.sample_length,tile.y.sample_length);
        for (const auto& item:available)
            if (auto image=item.lock();image && image->region==area && image->owner.lock()==p)
                return image->texture;
        return nullptr;
    }
    QSize textureSize() const override { return region.size(); }
    bool hasAlphaChannel() const override { return true; }
    bool hasMipmaps() const override { return true; }
    qint64 comparisonKey() const override { return qint64(this); }
    QRhiTexture* rhiTexture() const override { return texture.get(); }
    void commitTextureOperations(QRhi* rhi, QRhiResourceUpdateBatch* batch) override {
        if (!pending) return;
        // An upload consumes this request even if GPU allocation fails.
        const auto release=qScopeGuard([this]{pending.reset();});
        const bool fp = pending->linear_fp32;
        if (full && rhi->backend() == QRhi::D3D11) {
            const auto* handles = static_cast<const QRhiD3D11NativeHandles*>(rhi->nativeHandles());
            auto* device = static_cast<ID3D11Device*>(handles->dev);
            auto* ctx = static_cast<ID3D11DeviceContext*>(handles->context);
            auto allocate = [&](bool compute) {
                QRhiTexture::Flags flags = QRhiTexture::MipMapped;
                if (compute) flags |= QRhiTexture::UsedWithLoadStore;
                texture.reset(rhi->newTexture(fp ? QRhiTexture::RGBA32F : QRhiTexture::RGBA16F,
                                              mipmap::allocation(region.size()), 1, flags));
                return texture->create();
            };
            const bool alpha = pending->info.has_alpha;
            const bool compute = !alpha && allocate(true);
            if (!compute && !allocate(false)) {
                qWarning() << "Cannot allocate preview" << region.size();
                texture.reset();
                return;
            }
            auto* native = reinterpret_cast<ID3D11Texture2D*>(texture->nativeTexture().object);
            const UINT w = pending->width, h = pending->height;
            if (!alpha) {
                D3D11_BOX box{0, 0, 0, w, h, 1};
                ctx->UpdateSubresource(native, 0, &box, pixelData(pending), w * (fp ? 16 : 8), 0);
            }
            if (!compute || !mipmap::generate(device, ctx, native, w, h, fp)) {
                if (compute) qWarning() << "Using CPU mipmaps for" << region.size();
                try {
                    if (fp) mipmap::uploadCpu(ctx, native, pending->rgba_fp32, w, h, alpha);
                    else mipmap::uploadCpu(ctx, native, pending->rgba_fp16, w, h, alpha);
                } catch (const std::exception& ex) {
                    qWarning() << "Cannot prepare preview" << region.size() << ex.what();
                    texture.reset();
                    return;
                }
            }
            if (!alpha) publish();
            return;
        }
        texture.reset(rhi->newTexture(fp ? QRhiTexture::RGBA32F : QRhiTexture::RGBA16F, textureSize(), 1,
            QRhiTexture::MipMapped | QRhiTexture::UsedWithGenerateMips));
        if (!texture->create()) {
            qWarning() << "Texture allocation failed" << textureSize();
            texture.reset();
            return;
        }
        const int stride=fp?16:8;
        const auto data=pixelData(pending);
        const auto row=qsizetype(region.width())*stride;
        QByteArray pixels(row*region.height(),Qt::Uninitialized);
        if(region.width()==int(pending->width))
            memcpy(pixels.data(),data+row*region.y(),pixels.size());
        else for(int y=0;y<region.height();++y)
            memcpy(pixels.data()+row*y,data+stride*(size_t(region.y()+y)*pending->width+region.x()),row);
        if (pending->info.has_alpha) {
            using hdrbridge::preview::premultiply_for_upload;
            const auto count = size_t(region.width()) * region.height();
            if (fp) premultiply_for_upload(reinterpret_cast<float*>(pixels.data()), count);
            else premultiply_for_upload(reinterpret_cast<uint16_t*>(pixels.data()), count);
        }
        QRhiTextureSubresourceUploadDescription bytes(pixels);
        batch->uploadTexture(texture.get(), QRhiTextureUploadDescription({0, 0, bytes}));
        batch->generateMips(texture.get());
        if (!pending->info.has_alpha && rhi->backend()==QRhi::D3D11) publish();
    }
};

class Factory final : public QQuickTextureFactory {
    Pixels pixels;
    QRect region;
    bool full;
public:
    Factory(Pixels image,const hdrbridge::preview::Tile& t, bool preview=false) : pixels(std::move(image)),
        region(t.x.sample_offset,t.y.sample_offset,t.x.sample_length,t.y.sample_length), full(preview) {}
    int textureByteCount() const override { return region.width()*region.height()*(pixels->linear_fp32?16:8); }
    QSize textureSize() const override { return region.size(); }
    QSGTexture* createTexture(QQuickWindow*) const override { return new FloatTexture(pixels,region,full); }
};

// The asynchronous request supplies tile zero. Other tiles share the same decoded raster.
class TileImages final : public QQuickImageProvider {
    QMutex mutex;
    std::weak_ptr<hdrbridge::PreviewImage> image;
    std::vector<hdrbridge::preview::Tile> tiles;
    int serial=0;
public:
    TileImages() : QQuickImageProvider(Texture) {}
    QVariantList prepare(const Pixels& p) {
        QMutexLocker lock(&mutex);
        tiles=previewTiles(p);
        image=p;
        ++serial;
        QVariantList result;
        if(tiles.size()==1)return result;
        const auto w=float(p->width), h=float(p->height);
        for(const auto& [x,y]:tiles) {
            result<<QVariantMap{
                {"ratio",w/h},
                {"url",QString("image://tiles/%1/%2").arg(serial).arg(result.size())},
                {"bounds",QVector4D(x.offset/w,y.offset/h,(x.offset+x.length)/w,(y.offset+y.length)/h)},
                {"sample",QVector4D(x.sample_offset/w,y.sample_offset/h,x.sample_length/w,y.sample_length/h)}};
        }
        return result;
    }
    QQuickTextureFactory* requestTexture(const QString& id,QSize* size,const QSize&) override {
        QMutexLocker lock(&mutex);
        auto p=image.lock();
        const auto i=id.section('/',1).toUInt();
        if(!p||id.section('/',0,0).toInt()!=serial||i>=tiles.size())return nullptr;
        auto texture=new Factory(p,tiles[i]);
        if(size)*size=texture->textureSize();
        return texture;
    }
};

inline Pixels thumbnail(const std::filesystem::path& path, hdrbridge::DecodeOptions options,
                        std::atomic_bool* cancel) {
    using namespace hdrbridge::detail;
    const ThumbnailTarget target{448, false};
    auto src = decode_input_uncached(path, {}, cancel, options, false, target);
    if (!src.has_pixels() || *cancel) return {};
    auto p = std::make_shared<hdrbridge::PreviewImage>();
    p->info = src.info;
    const auto scale = target.scale(src.info.width, src.info.height);
    p->info.width = p->width = std::max(1L, std::lround(src.info.width * scale));
    p->info.height = p->height = std::max(1L, std::lround(src.info.height * scale));
    if (scale < 1.) resize_preview(src, *p, target.edge, {}, cancel);
    else p->rgba_fp16 = pq2020_to_scrgb_half(src, {}, cancel);
    return p;
}

class Response final : public QQuickImageResponse {
    std::atomic_bool stop{false};
    Pixels result;
    QString error;
    bool usePreviewMips = false;
public:
    void cancel() override { stop = true; }
    QString errorString() const override { return error; }
    QQuickTextureFactory* textureFactory() const override {
        return result ? new Factory(result,previewTiles(result).front(),usePreviewMips) : nullptr;
    }
    void load(const QString& id, bool full, std::function<void(Pixels)> ready) {
        try {
            const auto parts = id.split('/');
            const auto path = QString::fromUtf8(QByteArray::fromBase64(parts.last().toLatin1(), QByteArray::Base64UrlEncoding));
            hdrbridge::DecodeOptions decode;
            int preset = parts.value(1).toInt();
            decode.color=inputColor(preset);
            if (!stop) {
                if (full) {
                    if (parts.value(4)=="1") decode.working=hdrbridge::WorkingFormat::linear_fp32;
                    result = std::make_shared<hdrbridge::PreviewImage>(
                        hdrbridge::decode_preview(path.toStdWString(), UINT32_MAX, {}, &stop, decode));
                    usePreviewMips = previewTiles(result).size() == 1;
                    if (!stop) ready(result);
                } else {
                    result = thumbnail(path.toStdWString(), decode, &stop);
                }
            }
            if (stop || !result) error = "Cancelled";
        } catch (const std::exception& ex) {
            error = QString::fromUtf8(ex.what());
        }
    }
    void complete() {
        emit finished();
    }
};

class Images final : public QQuickAsyncImageProvider {
    QThreadPool thumbnails, viewer;
    QMutex mutex;
    QSet<Response*> active;
    bool closing=false;
public:
    std::function<void(QString, Pixels)> previewReady;
    Images() {
        thumbnails.setMaxThreadCount(2);
        thumbnails.setThreadPriority(QThread::LowPriority);
        viewer.setMaxThreadCount(1);
    }
    ~Images() override { shutdown(); }

    // Qt can retain a provider beyond the window lifetime. Drain codec workers
    // explicitly before process cleanup releases shared decoder tables.
    void shutdown() {
        {
            QMutexLocker lock(&mutex);
            closing=true;
            for (auto* response:active) response->cancel();
        }
        thumbnails.waitForDone();
        viewer.waitForDone();
    }
    QQuickImageResponse* requestImageResponse(const QString& id, const QSize&) override {
        auto response = new Response;
        const bool full = id.startsWith("full/");
        (full ? viewer : thumbnails).start([this, response, id, full, notify = previewReady] {
            {
                QMutexLocker lock(&mutex);
                if(closing)response->cancel();
                else active.insert(response);
            }
            response->load(id, full, [&](Pixels image) { notify(id, image); });
            {
                QMutexLocker lock(&mutex);
                active.remove(response);
            }
            response->complete();
        });
        return response;
    }
};
} // namespace quick
