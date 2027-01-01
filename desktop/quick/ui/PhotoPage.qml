pragma ComponentBehavior: Bound
import QtQuick

Rectangle {
    id:photoPage
    property HdrImage photo: HdrImage {
        statusColor:photoPage.imageStatusColor
        width:parent?parent.width:0
        height:parent?parent.height:0
    }
    function buttonKey(button,event){
        if((event.modifiers&~Qt.KeypadModifier)||
           (event.key!==Qt.Key_Return&&event.key!==Qt.Key_Enter))return
        event.accepted=true
        if(!event.isAutoRepeat)button.click()
    }
    function actionKey(row,event){
        if((event.modifiers&~Qt.KeypadModifier)||
           (event.key!==Qt.Key_Left&&event.key!==Qt.Key_Right))return
        const buttons=row.children.filter(b=>b.visible&&b.enabled&&b.click)
        const i=buttons.findIndex(b=>b.activeFocus)
        if(i<0)return
        const step=event.key===Qt.Key_Right?1:-1
        buttons[(i+step+buttons.length)%buttons.length].forceActiveFocus(Qt.TabFocusReason)
        event.accepted=true
    }
    function tr(key) { return bridge.translate(key,bridge.language) }
    function typeface(value){
        if(bridge.language===4&&/[\u3040-\u30ff\u3400-\u9fff]/.test(value))return "Yu Gothic UI"
        return /[\u3400-\u9fff]/.test(value)?"Microsoft YaHei UI":"Ubuntu"
    }
    function shade(hex) {
        if(light)hex=({"202329":"f2f3f5","17191d":"ffffff","353b44":"e2e8ef","3d434d":"bbc3cc",
                      "edf1f5":"1f2937","a4adbb":"505f70","71c4ff":"096ab0","294662":"d0e5f5",
                      "101114":"d9dce1","70d692":"167c41"})[hex]||hex
        let v=parseInt(hex,16)
        function linear(c) { let x=c/255; return bridge.hdr ? Math.pow((x+0.055)/1.055,2.4) : x }
        return Qt.rgba(linear(v>>16),linear((v>>8)&255),linear(v&255),1)
    }
    readonly property color warningColor: shade("f48076")
    readonly property color imageStatusColor: shade("84909e")
    readonly property color panel: shade("202329")
    readonly property color base: shade("17191d")
    readonly property color hover: shade("353b44")
    readonly property color line: shade("3d434d")
    readonly property color ink: shade("edf1f5")
    readonly property color muted: shade("a4adbb")
    readonly property color blue: shade("71c4ff")
    readonly property color selected: shade("294662")
    color: shade("101114")
    property var current: null
    property var details: ({})
    readonly property var languages:["English","Español","Français","Русский","日本語","简体中文"]
    readonly property var appearances:["System","Light","Dark"]
    readonly property var workingFormats:["PQ16","Linear FP32"]
    readonly property bool fp32:bridge.fp32
    property int appearance:bridge.get("appearance",0)
    property bool syncInterface:true
    function refreshInterface(){
        const lang=bridge.get("language",bridge.language)
        if(lang!==bridge.language)bridge.language=lang
        appearance=bridge.get("appearance",appearance)
    }
    Connections {
        target:photoPage.Window.window
        enabled:photoPage.syncInterface
        function onActiveChanged(){if(target.active)photoPage.refreshInterface()}
    }
    readonly property bool light:appearance===1||(appearance===0&&Application.styleHints.colorScheme===Qt.Light)

    function previewId(f,preset,revision){
        return preset+"/"+(f.version||f.stamp+"-"+f.size)+"/"+revision+"/"+(fp32?1:0)+"/"+f.key
    }
    function reportRows(part="all"){
        const f=current,d=details,rows=[]
        function line(value,muted=false,size=14,gap=3,alert=false){
            if(value)rows.push({value:String(value),muted,size,gap,alert})
        }
        function section(title){line(tr(title),true,13,12)}
        if(!f){line(tr("No file selected"),true);return rows}
        line(f.name,false,16,0)
        line(f.path.substring(0,f.path.lastIndexOf("/")+1),true,13)
        if(f.dir)return rows
        line([d.width?d.width+" × "+d.height+"  ·  "+(d.width*d.height/1e6).toFixed(2)+" MP":"",f.size>=1048576?(f.size/1048576).toFixed(2)+" MiB":Math.ceil(f.size/1024)+" KiB"].filter(Boolean).join("  ·  "),false,15,10)
        if(!d.width){line(d.error||tr("Inspecting…"),true,14,4,!!d.error);return rows}
        const transfer=d.resolvedColor?.transferName
        line([d.format,d.bitDepth?d.bitDepth+" bit":"",d.gainMapPresent?tr("HDR gain map"):d.assetKind==="direct-hdr"?"HDR":d.assetKind==="non-HDR"?"SDR":d.assetKind,!d.gainMapPresent&&transfer&&transfer!=="unknown"?transfer:""].filter(Boolean).join("  ·  "),true)
        if(d.DateTimeOriginal)line(tr("Taken")+"  "+d.DateTimeOriginal.replace(/^(\d{4}):(\d\d):(\d\d)/,"$1-$2-$3").replace("T"," "),true)
        if(f.stamp)line(tr("Modified")+"  "+Qt.formatDateTime(new Date(f.stamp),"yyyy-MM-dd hh:mm:ss"),true)
        let make=d.Make||"", model=d.Model||""
        line((model.toLowerCase().startsWith(make.toLowerCase())?model:make+" "+model).trim(),false,15,10)
        line(d.LensModel)
        const exposure=[]
        for(const [k,a,b] of [["FocalLength",""," mm"],["FocalLengthIn35mmFormat",""," mm "+tr("equivalent")],["FNumber","ƒ/",""],["ExposureTime",""," s"],["ISO","ISO ",""]]){
            if(d[k]&&d[k]!=="0")exposure.push(a+d[k]+b)
        }
        line(exposure.join("  ·  "))
        if(part==="beforeHistogram"){
            section("Histogram")
            return rows
        }
        if(part==="signals")rows.length=0
        if(d.signalWarning)line(tr(d.signalWarning),false,14,9,true)
        function join(parts){return parts.filter(Boolean).join("  ·  ")}
        function number(value){
            if(!Number.isFinite(value))return "—"
            return String(Number(value.toPrecision(5)))
        }
        function channels(value){
            if(!Array.isArray(value))return number(value)
            return value.every(v=>v===value[0])?number(value[0]):value.map(number).join(" / ")
        }
        function dimensions(data){return data.width+" × "+data.height}
        function status(value){
            return tr(({present:"Present",absent:"Absent","read-error":"Read error"})[value]||"Unsupported")
        }
        function signal(data){
            const space=({1:"BT.709",9:"BT.2020",12:"Display P3"})[data.primaries]
            const curve=({1:"BT.709",8:tr("Linear"),13:"sRGB",14:"BT.2020 SDR",16:"PQ / ST 2084",18:"HLG / BT.2100"})[data.transfer]
            const range=({full:tr("Full range"),limited:tr("Limited range")})[data.range]
            line(join([space,curve,range]))
            line("CICP  "+[data.primaries,data.transfer,data.matrix].join(" / "),true,13)
        }
        const format=join([d.codec,d.pixelFormat,d.colorModel,d.chroma,d.isFloat?tr("Float"):"",d.hasAlpha?tr("Alpha"):""])
        if(format){section("Format");line(format)}
        if(d.inputInterpretation){section("Interpret Image");line(d.inputInterpretation)}
        if(d.resolvedColor){
            const color=d.resolvedColor
            section("Resolved color")
            line(color.source+(color.conflict?tr(" — Color signaling conflict"):""),false,14,3,color.conflict)
            signal(color)
        }
        if(d.nativeSignal){
            section("Native color signal")
            if(d.nativeSignal.present){line(d.nativeSignal.description);signal(d.nativeSignal)}
            else line(tr("Absent"))
        }
        if(d.iccSignal){
            const icc=d.iccSignal
            section("ICC profile signal")
            if(icc.present){
                line(join([icc.description||tr("Unreadable / unnamed"),icc.version?"ICC "+icc.version:""]))
                if(icc.cicpPresent)signal(icc)
                else line(tr("ICC CICP absent"),true,13)
                if(icc.transferName)line(icc.transferName)
            }else line(tr("Absent"))
        }
        if(d.metadata){
            section("Metadata status")
            line(join(["EXIF  "+status(d.metadata.exif),"XMP  "+status(d.metadata.xmp)]))
            line(join(["ICC  "+status(d.metadata.icc),tr("Orientation")+"  "+status(d.metadata.orientation)]))
        }
        if(d.gainMapPresent){
            section("Gain map family")
            line(d.gainMapFamily)
            const base=d.baseRendition,layout=d.gainMapLayout,meta=d.gainMapMetadata,hdr=d.reconstructedHdr
            if(base){
                section("Base rendition")
                line(join([dimensions(base),base.bitDepth+" bit",base.codec,base.channels+tr(" channels")]))
                line(join([base.colorSpace,base.transfer]))
            }
            if(d.gainMapSize){
                section("Gain map size")
                line(dimensions(d.gainMapSize))
            }
            if(layout){
                section("Gain map layout")
                line(layout.channels===3?tr("RGB (3 channels)"):layout.channels===1?tr("Mono (1 channel)"):tr("Unknown channels"))
                line(tr("Scale")+"  "+number(layout.scaleX)+"× / "+number(layout.scaleY)+"×")
            }
            if(meta){
                section("Gain map metadata")
                line(tr("Capacity")+"  "+number(meta.hdrCapacityMin)+"× – "+number(meta.hdrCapacityMax)+"×")
                line("log₂  "+number(meta.baseHdrHeadroom)+" – "+number(meta.alternateHdrHeadroom))
                line(tr("Minimum gain")+"  "+channels(meta.gainMapMin))
                line(tr("Maximum gain")+"  "+channels(meta.gainMapMax))
                line(tr("Gamma")+"  "+channels(meta.gamma))
                line(tr("Base offset")+"  "+channels(meta.baseOffset))
                line(tr("Alternate offset")+"  "+channels(meta.alternateOffset))
                line(tr("Use base color space")+"  "+tr(meta.useBaseColorSpace?"Yes":"No"))
            }
            if(hdr){
                section("Reconstructed HDR")
                line(join([dimensions(hdr),hdr.colorSpace,hdr.transfer,hdr.precision]))
            }
        }
        return rows
    }
    function formattedReport(part="all"){
        function escape(v){
            return v.replace(/&/g,"&amp;").replace(/</g,"&lt;").replace(/>/g,"&gt;").replace(/\r?\n/g,"<br>")
        }
        return reportRows(part).map(row=>{
            const color=row.alert?warningColor:row.muted?muted:ink
            return "<p style=\"margin:"+row.gap+"px 0 0 0;color:"+color+";font-size:"+row.size+
                "px;font-family:'"+typeface(row.value)+"'\">"+escape(row.value)+"</p>"
        }).join("")
    }
    readonly property var imageFilters:[tr("All supported images")+" (*.avif *.bmp *.exr *.gif *.heif *.heic *.hif *.hsp *.jpg *.jpeg *.jpe *.jfif *.jxl *.jxr *.wdp *.hdp *.png *.tif *.tiff *.webp)",
            "AVIF (*.avif)", "BMP (*.bmp)", "GIF (*.gif)", "HEIF (*.heif *.heic *.hif)",
            "Panasonic HLG Photo (*.hsp)", "JPEG (*.jpg *.jpeg *.jpe *.jfif)", "JPEG XL (*.jxl)",
            "JPEG XR (*.jxr *.wdp *.hdp)", "PNG (*.png)", "OpenEXR (*.exr)", "TIFF (*.tif *.tiff)",
            "WebP (*.webp)", tr("All files (*.*)")]
}
