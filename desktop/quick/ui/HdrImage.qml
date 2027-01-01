pragma ComponentBehavior: Bound
import QtQuick

Item {
    id: box
    required property color statusColor
    property string key
    property vector4d mapping: Qt.vector4d(0,0,0,0)
    property bool fp32:false
    property var frame:null
    property var tiles:[]
    property int serial:0
    readonly property bool framed:!!frame?.ratio
    readonly property real ratio: framed ? frame.ratio : tiles.length ? tiles[0].ratio : raw.implicitWidth / Math.max(1,raw.implicitHeight)
    readonly property bool ready: raw.status === Image.Ready
    readonly property bool failed: raw.status === Image.Error
    property bool bypass:false
    property bool showError:true
    readonly property alias rendered: surface
    Image {
        id: raw
        source: box.key ? "image://hdr/" + box.key : ""
        asynchronous: true
        cache: !box.key.startsWith("full/")
        visible: false
        mipmap: true
    }
    Image {
        id: mask
        visible:false;cache:false;mipmap:true
        source:box.framed?"image://tools/mask/"+box.frame.mask:""
    }
    Image {
        id: bg
        visible:false;cache:false
        source:box.framed?"image://backdrops/"+box.serial:""
    }
    Item {
        id: surface
        anchors.centerIn: parent
        anchors.alignWhenCentered: false
        width: Math.min(box.width,box.height * box.ratio)
        height: width / Math.max(0.00001,box.ratio)
        visible: box.ready
        property vector4d fbox: box.framed ? box.frame.rect : Qt.vector4d(0,0,1,1)
        property vector4d fprm: box.framed ? Qt.vector4d(box.frame.radius,box.frame.sigma,
            box.frame.ink<0 ? Math.max(203,Math.min(box.frame.white,box.mapping.y))/80 : box.frame.ink,box.frame.strip) : Qt.vector4d(0,0,0,0)
        Region {source:raw;piece:box.tiles[0]||null}
        Repeater {
            model:Math.max(0,box.tiles.length-1)
            delegate:Region {
                id:region
                required property int index
                piece:box.tiles[index+1]||null
                source:tileImage
                Image {
                    id:tileImage
                    visible:false;cache:false;mipmap:true
                    source:region.piece?.url||""
                }
            }
        }
    }
    component Region:ShaderEffect {
        required property var source
        required property var piece
        property var caption: box.framed ? mask : source
        property var backdrop: box.framed ? bg : source
        property vector4d fbox: surface.fbox
        property vector4d fprm: surface.fprm
        property vector4d config: Qt.vector4d(box.fp32?1:0,box.framed?box.ratio:0,box.framed?box.frame.strength:0,0)
        // sourceSize can temporarily be zero without a size change notification
        // when the next file has the same dimensions. Read the loaded raster.
        readonly property vector2d raster: box.ready && !piece && box.key.startsWith("full/") && GraphicsInfo.api === GraphicsInfo.Direct3D11
            ? Qt.vector2d(raw.implicitWidth, raw.implicitHeight) : Qt.vector2d(0,0)
        property vector4d sampleRect:piece?piece.sample:Qt.vector4d(0,0,1,1)
        property vector4d drawRect:{
            if(!piece)return Qt.vector4d(0,0,1,1)
            const b=piece.bounds
            const l=b.x===0?0:fbox.x+b.x*fbox.z, t=b.y===0?0:fbox.y+b.y*fbox.w
            const r=b.z===1?1:fbox.x+b.z*fbox.z, d=b.w===1?1:fbox.y+b.w*fbox.w
            return Qt.vector4d(l,t,r-l,d-t)
        }
        x:surface.width*drawRect.x
        y:surface.height*drawRect.y
        width:surface.width*drawRect.z
        height:surface.height*drawRect.w
        property real hdr: bridge.hdr ? 1 : 0
        property vector4d map0: box.mapping
        fragmentShader: "qrc:/display.frag.qsb"
    }
    Text {
        visible: box.key && !box.ready && (box.showError || !box.failed)
        anchors.centerIn: parent
        color: box.statusColor
        text: raw.status === Image.Error ? "!" : "…"
        font.family: "Ubuntu"
    }
}
