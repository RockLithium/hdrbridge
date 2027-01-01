pragma ComponentBehavior: Bound
import QtQuick

Item {
    id: composite
    property alias source: encoded.source
    property alias sourceClipRect: encoded.sourceClipRect
    property alias mipmap: encoded.mipmap
    property alias cache: encoded.cache
    property alias smoothImage: encoded.smooth
    property real gamma:0
    property real white: 203
    property bool displayP3:false
    Image {
        id: encoded
        anchors.fill: parent
        visible: !bridge.hdr
    }
    DisplayLayer {
        anchors.fill: parent
        visible: bridge.hdr
        source: encoded
        gamma: composite.gamma
        white: composite.white
        displayP3:composite.displayP3?1:0
    }
}
