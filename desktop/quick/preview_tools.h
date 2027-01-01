#pragma once
#include "images.h"
#include "codecs/uhdr_helpers.h"
#include "color/gamut.h"
#include "color/hdr_transfer.h"
#include "photo_frame/frame_composite.h"
#include "hdr_rgb_scope.h"
#include <QBuffer>
#include <QFile>
#include <QImageReader>
#include <QPainter>
#include <QtEndian>
#include <QVector4D>
#include <qfloat16.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>

namespace quick {
struct ToolImages : QQuickImageProvider {
    ToolImages(): QQuickImageProvider(Image) {}
    QHash<QString,QImage> images;
    QMutex mutex;
    void put(QString key,QImage image) {
        QMutexLocker lock(&mutex);
        images.insert(key,image);
    }
    QImage requestImage(const QString& id,QSize* size,const QSize&) override {
        QMutexLocker lock(&mutex);
        auto result=images.value(id.section('/',0,0));
        if(size)*size=result.size();
        return result;
    }
};

inline hdrbridge::ConversionOptions frameOptions(const QVariantMap& d) {
    hdrbridge::ConversionOptions o;
    o.photo_frame=d.value("frame").toInt()>0;
    o.frame_style=std::max(0,d.value("frame").toInt()-1);
    o.frame_background=d.value("bg").toInt();
    o.frame_camera=d.value("camera",true).toBool();
    o.frame_parameters=d.value("parameters",true).toBool();
    o.frame_caption1=d.value("caption").toString().trimmed().toStdString();
    o.frame_caption2=d.value("params").toString().trimmed().toStdString();
    const auto assets=QCoreApplication::applicationDirPath()+"/assets/";
    o.frame_font_path=(assets+"fonts/Roboto-Bold.ttf").toStdString();
    o.frame_logo_path=(assets+"frame-logos").toStdString();
    return o;
}

struct Sample {
    std::array<double,3> rgb;
    double alpha;
};
inline Sample pixel(const hdrbridge::PreviewImage& p, size_t index, QVector4D params) {
    auto at=index*4;
    auto read=[&](int k){return p.linear_fp32 ? double(p.rgba_fp32[at+k]) :
        double(qFromUnaligned<qfloat16>(p.rgba_fp16.data()+at+k));};
    double alpha=read(3);
    if(alpha<=0) return {};
    std::array<double,3> rgb;
    if(p.linear_fp32) rgb={read(0)*128,read(1)*128,read(2)*128};
    else {
        rgb=hdrbridge::detail::apply_gamut_matrix(hdrbridge::detail::kRec709ToRec2020,read(0)*80,read(1)*80,read(2)*80);
        for(auto& v:rgb)v=std::max(0.,v);
    }
    if(params.x()>0 && params.x()!=params.y())
        rgb=hdrbridge::map_preview_rgb(rgb,params.x(),params.y(),params.z(),params.w(),p.linear_fp32);
    return {rgb,alpha};
}

// An Image provider can normalize a floating QImage to RGBA8. Keep the
// linear background on the same explicit RGBA16F path as thumbnails.
class Backdrops : public QQuickImageProvider {
    QMutex mutex;
    Pixels pixels;
public:
    Backdrops() : QQuickImageProvider(Texture) {}
    void put(Pixels p) {
        QMutexLocker lock(&mutex);
        pixels=std::move(p);
    }
    QQuickTextureFactory* requestTexture(const QString&, QSize* size, const QSize&) override {
        QMutexLocker lock(&mutex);
        if (!pixels) return nullptr;
        if (size) *size=QSize(pixels->width,pixels->height);
        return new Factory(pixels,previewTiles(pixels).front());
    }
};

class FrameCards final : public QQuickImageProvider {
    struct Sheet {
        QByteArray base, gain;
        std::array<float,256> linear{}, boost{};
        Sheet() {
            QFile file(":/frame/cards.jpg");
            if(!file.open(QIODevice::ReadOnly))return;
            base=file.readAll();
            hdrbridge::detail::UhdrDecoderPtr dec(uhdr_create_decoder());
            uhdr_compressed_image_t input{base.data(),size_t(base.size()),size_t(base.size()),
                UHDR_CG_UNSPECIFIED,UHDR_CT_UNSPECIFIED,UHDR_CR_UNSPECIFIED};
            if(!dec || uhdr_dec_set_image(dec.get(),&input).error_code!=UHDR_CODEC_OK ||
               uhdr_dec_probe(dec.get()).error_code!=UHDR_CODEC_OK)return;
            auto* map=uhdr_dec_get_gainmap_image(dec.get());
            auto* meta=uhdr_dec_get_gainmap_metadata(dec.get());
            if(!map || !meta)return;
            gain=QByteArray(static_cast<const char*>(map->data),map->data_sz);
            // The embedded P3 sheet uses a full-size monochrome map with zero offsets.
            for(int i=0;i<256;++i) {
                const float c=i/255.f;
                linear[i]=c<=.04045f?c/12.92f:std::pow((c+.055f)/1.055f,2.4f);
                boost[i]=std::exp2(std::lerp(std::log2(meta->min_content_boost[0]),
                    std::log2(meta->max_content_boost[0]),std::pow(c,1.f/meta->gamma[0])));
            }
        }
    };
public:
    FrameCards():QQuickImageProvider(Texture,ForceAsynchronousImageLoading) {}
    QQuickTextureFactory* requestTexture(const QString& id,QSize* size,const QSize&) override {
        static const Sheet sheet;
        const int n=id.toInt();
        if(n<0 || n>=48 || sheet.gain.isEmpty())return nullptr;
        auto tile=[n](const QByteArray& bytes) {
            QBuffer buffer;
            buffer.setData(bytes);
            buffer.open(QIODevice::ReadOnly);
            QImageReader reader(&buffer,"jpeg");
            const auto s=reader.size();
            const int w=s.width()/6,h=s.height()/8;
            reader.setClipRect(QRect(n%6*w,n/6*h,w,h));
            return reader.read();
        };
        const auto base=tile(sheet.base).convertToFormat(QImage::Format_RGB32);
        const auto gain=tile(sheet.gain).convertToFormat(QImage::Format_Grayscale8);
        if(base.isNull() || base.size()!=gain.size())return nullptr;
        if(size)*size=base.size();
        auto out=std::make_shared<hdrbridge::PreviewImage>();
        out->width=base.width();
        out->height=base.height();
        out->rgba_fp16.resize(size_t(out->width)*out->height*4);
        auto* dst=out->rgba_fp16.data();
        for(int y=0;y<base.height();++y) {
            auto* row=reinterpret_cast<const QRgb*>(base.constScanLine(y));
            auto* map=gain.constScanLine(y);
            for(int x=0;x<base.width();++x) {
                const float k=sheet.boost[map[x]];
                for(int c:{qRed(row[x]),qGreen(row[x]),qBlue(row[x])})
                    *dst++=hdrbridge::preview::TextureSample<uint16_t>::encode(sheet.linear[c]*k);
                *dst++=0x3c00;
            }
        }
        return new Factory(out,previewTiles(out).front());
    }
};

inline Pixels backdrop(const hdrbridge::PreviewImage& p,QVector4D params,int bg) {
    using namespace hdrbridge::frame;
    const double scale=std::min(1.,160./std::max(p.width,p.height));
    const int w=solid(bg)?1:std::max(4,int(std::round(p.width*scale)));
    const int h=solid(bg)?1:std::max(4,int(std::round(p.height*scale)));
    std::vector<Pixel> pixels(w*h);
    if(!solid(bg)) {
        for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
            auto [c,a]=pixel(p,size_t((y+.5)*p.height/h)*p.width+size_t((x+.5)*p.width/w),params);
            const double m=std::max({0.,c[0],c[1],c[2]})/203;
            const double k=a/203*(1.+m*.0203*.0203)/(1.+m);
            pixels[y*w+x]={float(c[0]*k),float(c[1]*k),float(c[2]*k)};
        }
        int radiusPx=std::max(1,int(std::round(std::max(w,h)*68./1024)));
        for(int i=0;i<2;++i) {
            box_axis(pixels,w,h,radiusPx,false);
            box_axis(pixels,w,h,radiusPx,true);
        }
    }
    auto out=std::make_shared<hdrbridge::PreviewImage>();
    out->width=w;
    out->height=h;
    out->rgba_fp16.resize(size_t(w)*h*4);
    const auto code=[&](float v){
        return hdrbridge::preview::TextureSample<uint16_t>::encode(std::clamp(surface(v,bg),0.f,1.f));
    };
    for(int i=0;i<w*h;++i){
        const auto& c=pixels[i];
        auto* rgba=out->rgba_fp16.data()+4*i;
        rgba[0]=code(c.r);rgba[1]=code(c.g);rgba[2]=code(c.b);rgba[3]=0x3c00;
    }
    return out;
}

struct FrameLayer {
    QImage mask;
    QVariantMap geometry;
    FrameLayer(const hdrbridge::PreviewImage& p,const hdrbridge::ConversionOptions& o) {
        using namespace hdrbridge::frame;
        if(!o.photo_frame||!visible(o,p.frame_has_logo||!p.frame_caption1.empty(),!p.frame_caption2.empty()))return;
        auto f=hdrbridge::render_preview_frame_overlay(p.width,p.height,p.exif,p.xmp,
            o.frame_font_path,o.frame_logo_path,std::min(13000u,std::max(p.width,p.height)),o);
        if(!f.width||!f.height)return;
        const int height=int(f.text_alpha.size()/(2*f.width));
        if(height) {
            mask=QImage(f.width,height,QImage::Format_RGB32);
            if(mask.isNull())throw std::bad_alloc();
            auto data=reinterpret_cast<QRgb*>(mask.bits());
            for(size_t i=0;i<f.text_alpha.size()/2;++i)data[i]=qRgb(f.text_alpha[i*2],f.text_alpha[i*2+1],0);
        } else {mask=QImage(1,1,QImage::Format_RGB32);mask.fill(Qt::black);}
        geometry={{"ratio",double(f.width)/f.height},{"rect",QVector4D(f.ox_norm,f.oy_norm,f.w_norm,f.h_norm)},
            {"radius",f.radius_norm},{"sigma",f.shadow_sigma_norm},{"strip",height?double(f.height)/height:1.},
            {"ink",o.frame_style==1?-1:ink(o.frame_style,o.frame_background)*203/80},
            {"white",max_white},{"strength",strength}};
    }
};

struct ScopeRequest {
    Pixels pixels;
    QVector4D params;
    int res=0;
    bool wave=false;
    int ticket=0;
    QSize panelSize;
    double dpr=1;
    auto grid() const {return hdrbridge::preview::ScopeGrid::make(pixels->width,pixels->height,res);}
};

// Dispatch and poll on Qt's render thread. Only bin counts cross to the worker.
class Scopes {
    template<class T> using Ptr=Microsoft::WRL::ComPtr<T>;
    using Scope=hdrbridge::preview::RgbScope;
    Ptr<ID3D11Device> device;
    Ptr<ID3D11DeviceContext> ctx;
    Ptr<ID3D11ComputeShader> shader[2];
    Ptr<ID3D11Buffer> constants,output,staging;
    Ptr<ID3D11UnorderedAccessView> uav;
    Ptr<ID3D11Texture2D> scratch;
    unsigned capacity=0;
    static void require(HRESULT hr) {
        if(FAILED(hr))throw std::runtime_error("Scope compute failed ("+std::to_string(hr)+")");
    }
    void init(QRhi* rhi) {
        const auto* h=static_cast<const QRhiD3D11NativeHandles*>(rhi->nativeHandles());
        if (device.Get()!=h->dev) {
            *this=Scopes{};
            device=static_cast<ID3D11Device*>(h->dev);
            ctx=static_cast<ID3D11DeviceContext*>(h->context);
        }
        if(constants)return;
        QFile source(":/scope.hlsl");
        if(!source.open(QFile::ReadOnly))throw std::runtime_error("Missing scope shader");
        const auto text=source.readAll();
        const D3D_SHADER_MACRO defs[]={{"HISTOGRAM","1"},{nullptr,nullptr}};
        for(int i=0;i<2;++i) {
            Ptr<ID3DBlob> cs;
            require(D3DCompile(text.constData(),text.size(),"scope",i?nullptr:defs,nullptr,"main","cs_5_0",0,0,&cs,nullptr));
            require(device->CreateComputeShader(cs->GetBufferPointer(),cs->GetBufferSize(),nullptr,shader[i].ReleaseAndGetAddressOf()));
        }
        D3D11_BUFFER_DESC desc{};
        desc.ByteWidth=36*sizeof(float);
        desc.BindFlags=D3D11_BIND_CONSTANT_BUFFER;
        require(device->CreateBuffer(&desc,nullptr,&constants));
    }
    // An alpha preview is premultiplied and rounded. Read straight pixels
    // from a bounded scratch texture so the scopes still measure the source.
    Ptr<ID3D11Texture2D> upload(const Pixels& p,const hdrbridge::preview::Tile& tile) {
        D3D11_TEXTURE2D_DESC tex{};
        if (scratch) scratch->GetDesc(&tex);
        const auto format=p->linear_fp32?DXGI_FORMAT_R32G32B32A32_FLOAT:DXGI_FORMAT_R16G16B16A16_FLOAT;
        const auto& [x,y]=tile;
        if (format!=tex.Format || tex.Width<x.length || tex.Height<y.length) {
            tex.ArraySize=tex.MipLevels=tex.SampleDesc.Count=1;
            tex.Format=format;
            tex.Width=x.length;tex.Height=y.length;
            tex.BindFlags=D3D11_BIND_SHADER_RESOURCE;
            require(device->CreateTexture2D(&tex,nullptr,scratch.ReleaseAndGetAddressOf()));
        }
        const UINT stride=p->linear_fp32?16:8;
        D3D11_BOX box{0,0,0,x.length,y.length,1};
        ctx->UpdateSubresource(scratch.Get(),0,&box,
            pixelData(p)+(size_t(y.offset)*p->width+x.offset)*stride,p->width*stride,0);
        return scratch;
    }
public:
#ifdef TEST_UI
    inline static std::atomic_size_t sharedTiles=0;
#endif
    void clear() {
        scratch.Reset(); output.Reset(); staging.Reset(); uav.Reset(); capacity=0;
    }
    void submit(QRhi* rhi,const ScopeRequest& request) {
        if (!rhi || rhi->backend()!=QRhi::D3D11) throw std::runtime_error("No D3D11 context");
        init(rhi);
        const auto& [p,params,res,wave,ticket,panelSize,dpr]=request;
        if(capacity!=Scope::bytes(wave)) {
            D3D11_BUFFER_DESC desc{};
            desc.ByteWidth=Scope::bytes(wave);
            desc.BindFlags=D3D11_BIND_UNORDERED_ACCESS;
            capacity=0;
            require(device->CreateBuffer(&desc,nullptr,output.ReleaseAndGetAddressOf()));
            D3D11_UNORDERED_ACCESS_VIEW_DESC view{};
            view.Format=DXGI_FORMAT_R32_UINT;view.ViewDimension=D3D11_UAV_DIMENSION_BUFFER;
            view.Buffer.NumElements=desc.ByteWidth/4;
            require(device->CreateUnorderedAccessView(output.Get(),&view,uav.ReleaseAndGetAddressOf()));
            desc.BindFlags=0;desc.Usage=D3D11_USAGE_STAGING;desc.CPUAccessFlags=D3D11_CPU_ACCESS_READ;
            require(device->CreateBuffer(&desc,nullptr,staging.ReleaseAndGetAddressOf()));
            capacity=desc.ByteWidth;
        }
        const auto grid=hdrbridge::preview::ScopeGrid::make(p->width,p->height,res);
        float cb[36]={params.x(),params.y(),params.z(),params.w()};
        cb[14]=float(grid.x.size);cb[15]=float(grid.y.size);
        cb[12]=float(p->width);cb[13]=float(p->height);
        cb[35]=p->linear_fp32?1.f:0.f;
        // Qt owns the immediate context. Restore the slots we touch, even if
        // resource allocation fails. ClearState would also reset Qt's bindings.
        struct Restore {
            ID3D11DeviceContext* ctx;
            Ptr<ID3D11ComputeShader> shader;
            Ptr<ID3D11ShaderResourceView> input;
            Ptr<ID3D11UnorderedAccessView> output;
            Ptr<ID3D11Buffer> buffer;
            ~Restore() {
                ctx->CSSetShaderResources(0,1,input.GetAddressOf());
                ctx->CSSetUnorderedAccessViews(0,1,output.GetAddressOf(),nullptr);
                ctx->CSSetConstantBuffers(0,1,buffer.GetAddressOf());
                ctx->CSSetShader(shader.Get(),nullptr,0);
            }
        } old{ctx.Get()};
        ctx->CSGetShader(&old.shader,nullptr,nullptr);
        ctx->CSGetShaderResources(0,1,&old.input);
        ctx->CSGetUnorderedAccessViews(0,1,&old.output);
        ctx->CSGetConstantBuffers(0,1,&old.buffer);
        const UINT zero[4]{};
        ctx->ClearUnorderedAccessViewUint(uav.Get(),zero);
        ctx->CSSetShader(shader[wave].Get(),nullptr,0);
        ctx->CSSetConstantBuffers(0,1,constants.GetAddressOf());
        ctx->CSSetUnorderedAccessViews(0,1,uav.GetAddressOf(),nullptr);
        const unsigned step=wave?16:128;
        auto tiles=previewTiles(p);
        std::vector<Ptr<ID3D11Texture2D>> shared;
        if (!p->info.has_alpha) {
            for (const auto& tile:tiles) {
                auto texture=FloatTexture::source(p,tile);
                if (!texture) { shared.clear(); break; }
                shared.push_back(texture);
            }
        }
        if (shared.empty()) tiles=hdrbridge::preview::texture_tiles(p->width,p->height,1024,0);
        else scratch.Reset();
        for(size_t i=0;i<tiles.size();++i) {
            const auto& [x,y]=tiles[i];
            const auto sx=grid.x.first(x.offset),sy=grid.y.first(y.offset);
            const auto nx=grid.x.end(x.offset+x.length)-sx,ny=grid.y.end(y.offset+y.length)-sy;
            if(!nx||!ny)continue;
            cb[8]=float(nx);cb[9]=float(ny);cb[10]=float(sx);cb[11]=float(sy);
            cb[16]=float(x.sample_offset);cb[17]=float(y.sample_offset);
            cb[20]=float(x.offset);cb[21]=float(y.offset);
            cb[22]=float(x.offset+x.length);cb[23]=float(y.offset+y.length);
            ctx->UpdateSubresource(constants.Get(),0,nullptr,cb,0,0);
            auto texture=shared.empty()?upload(p,tiles[i]):shared[i];
            Ptr<ID3D11ShaderResourceView> view;
            require(device->CreateShaderResourceView(texture.Get(),nullptr,&view));
            ctx->CSSetShaderResources(0,1,view.GetAddressOf());
            ctx->Dispatch((nx+step-1)/step,(ny+7)/8,1);
            ID3D11ShaderResourceView* none=nullptr;
            ctx->CSSetShaderResources(0,1,&none);
        }
        ctx->CopyResource(staging.Get(),output.Get());
#ifdef TEST_UI
        sharedTiles=shared.size();
#endif
    }
    bool poll(std::vector<uint32_t>& counts) {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        const auto hr=ctx->Map(staging.Get(),0,D3D11_MAP_READ,D3D11_MAP_FLAG_DO_NOT_WAIT,&mapped);
        if (hr==DXGI_ERROR_WAS_STILL_DRAWING) return false;
        require(hr);
        try {
            counts.resize(capacity/sizeof(uint32_t));
            memcpy(counts.data(),mapped.pData,capacity);
        }catch(...){ctx->Unmap(staging.Get(),0);throw;}
        ctx->Unmap(staging.Get(),0);
        return true;
    }
    static QImage render(const ScopeRequest& request,std::vector<uint32_t> counts,const std::atomic_int& version) {
        const auto& [p,params,res,wave,ticket,panelSize,dpr]=request;
        const auto grid=request.grid();
        if (counts.empty()) {
            counts.resize(wave?Scope::count:Scope::bins);
            for (unsigned y=0;y<grid.y.size;++y) {
                if (ticket!=version) return {};
                for (unsigned x=0;x<grid.x.size;++x) {
                    const auto [px,py]=grid.pixel(x,y);
                    const auto [rgb,a]=pixel(*p,size_t(py)*p->width+px,params);
                    const unsigned col=unsigned(uint64_t(px)*Scope::side/p->width);
                    for (unsigned c=0;c<3;++c) {
                        const double nits=std::clamp(rgb[c]*a,0.,10000.);
                        const auto pq=hdrbridge::transfer::nits_to_pq(nits);
                        if(wave) {
                            const auto code=nits>=10000.?1023u:unsigned(pq*1020);
                            ++counts[(c*Scope::side+code)*Scope::side+col];
                        } else ++counts[c*Scope::side+Scope::bin(pq)];
                    }
                }
            }
        }
        Scope result;
        result.update(counts.data(),grid.x.size*grid.y.size,
            {params.x(),params.y(),params.z(),params.w()},res,wave);
        // Compose in physical pixels. Only the label font and panel insets scale
        // with DPI. The trace and grid widths match the original desktop scope.
        QImage img(panelSize,QImage::Format_ARGB32_Premultiplied);
        if(img.isNull())return {};
        img.fill(QColor(18,20,24,215));
        QPainter painter(&img);
        painter.setRenderHint(QPainter::Antialiasing);
        const int w=img.width(),h=img.height();
        const auto px=[dpr](int v){return qRound(v*dpr);};
        const auto pq=[](double n){return hdrbridge::transfer::nits_to_pq(n);};
        QFont font("Ubuntu");
        font.setPixelSize(std::max(1,px(11)));
        font.setHintingPreference(QFont::PreferFullHinting);
        painter.setFont(font);
        const QPen gridPen(QColor(190,200,218,wave?105:85),1,Qt::DashLine,Qt::FlatCap);
        if(wave) {
            const int left=px(32),top=px(9),right=w-px(3),bottom=h-top;
            const QSize size(right-left,bottom-top);
            if(!size.isEmpty()){
                QImage raw(reinterpret_cast<uchar*>(result.waveform.data()),Scope::side,Scope::side,QImage::Format_ARGB32_Premultiplied);
                painter.drawImage(left,top,raw.scaled(size,Qt::IgnoreAspectRatio,Qt::SmoothTransformation));
            }
            for(int n:{0,10,203,1000,10000}) {
                const int y=top+qRound((bottom-top)*(1-pq(n)));
                painter.setPen(gridPen);
                painter.drawLine(QLineF(left,y+.5,right,y+.5));
                painter.setPen(QColor(222,228,240));
                painter.drawText(QRect(0,y-top,left-px(3),2*top),Qt::AlignRight|Qt::AlignVCenter,
                                 n<1000?QString::number(n):QString::number(n/1000)+"k");
            }
        } else {
            const int bottom=h-px(22)-3;
            const int split=qRound(pq(203)*w);
            painter.fillRect(split,2,w-split-2,bottom-2,QColor(56,62,74,105));
            painter.setPen(gridPen);
            for(int n:{400,1000,2000,4000}){
                const double x=std::floor(pq(n)*w)+.5;
                painter.drawLine(QLineF(x,2,x,bottom));
            }
            drawHistogram(painter,result,w,bottom);
            if(params.y()>0 && params.y()<=10000){
                painter.setPen(QPen(QColor(255,200,170,235),1.3,Qt::DashLine,Qt::FlatCap));
                const double x=pq(params.y())*w;
                painter.drawLine(QLineF(x,2,x,bottom));
            }
            painter.setPen(QColor(218,224,238));
            painter.drawText(QRect(2,bottom,split-2,px(22)),Qt::AlignCenter,"SDR");
            painter.drawText(QRect(split,bottom,w-2-split,px(22)),Qt::AlignCenter,"HDR");
        }
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QColor(110,120,138,140));
        painter.drawRect(QRectF(.5,.5,w-1,h-1));
        painter.end();
        return img;
    }
private:
    static void drawHistogram(QPainter& painter,const Scope& result,int w,int bottom) {
        const QColor fill[]={{240,85,85,46},{95,220,120,46},{90,165,255,46}};
        const QColor stroke[]={{245,112,112,232},{112,232,138,232},{108,185,255,232}};
        constexpr int bins=Scope::side;
        const int columns=std::clamp(w-4,2,bins);
        // Keep narrow peaks when several bins share a physical pixel.
        std::array<std::array<double,bins>,3> plot{};
        double top=1;
        for(int c=0;c<3;++c) {
            const auto* data=result.histogram.data()+c*bins;
            for(int i=0;i<bins;++i) {
                const double v=.25*data[std::max(0,i-1)]+.5*data[i]+.25*data[std::min(bins-1,i+1)];
                auto& column=plot[c][i*columns/bins];
                column=std::max(column,v);
                if(i>1&&i<bins-2)top=std::max(top,v);
            }
        }
        for(int c=0;c<3;++c) {
            QPolygonF curve;
            for(int i=0;i<columns;++i)curve<<QPointF(2+i*(w-4.)/(columns-1),bottom-(bottom-6)*std::sqrt(std::min(1.,plot[c][i]/top)));
            QPolygonF area=curve;
            area<<QPointF(w-2,bottom)<<QPointF(2,bottom);
            painter.setPen(Qt::NoPen);
            painter.setBrush(fill[c]);
            painter.drawPolygon(area);
            painter.setPen(QPen(stroke[c],1.65,Qt::SolidLine,Qt::FlatCap,Qt::MiterJoin));
            painter.drawPolyline(curve);
        }
    }
};
} // namespace quick
