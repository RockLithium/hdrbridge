pragma ComponentBehavior: Bound
import QtQuick

ShaderEffect {
    property var source
    property real white:203
    property real displayP3:0
    property real gamma:0
    fragmentShader:"qrc:/srgb.frag.qsb"
}
