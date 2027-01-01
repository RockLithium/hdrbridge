pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic

ComboBox {
    id: combo
    required property PhotoPage theme
    component T:Text {
        font.family:combo.theme.typeface(text);font.pixelSize:14;color:combo.theme.ink
        textFormat:Text.PlainText;verticalAlignment:Text.AlignVCenter;elide:Text.ElideRight
    }
    // Translating a new model resets QQuickComboBox's selection. Keep keys stable.
    property bool translateOptions:false
    function label(value){return translateOptions?combo.theme.tr(value):value}
    displayText:label(currentText)
    implicitHeight:30; implicitWidth:130; font.family:"Ubuntu"; font.pixelSize:14
    leftPadding:9; rightPadding:24; opacity:enabled?1:0.5
    contentItem:T {text:combo.displayText;fontSizeMode:Text.HorizontalFit;minimumPixelSize:11}
    indicator:Glyph {
        icon:"down";pen:combo.theme.muted
        width:combo.rightPadding;height:combo.height;x:combo.width-width
    }
    background:Rectangle {radius:4;color:combo.theme.base;border.color:combo.hovered?combo.theme.muted:combo.theme.line}
    popup:Popup {
        y:combo.height; width:Math.max(combo.width,168); padding:3
        height:Math.min(342,combo.count*24+6); margins:8
        contentItem:ListView {
            clip:true; model:combo.popup.visible ? combo.delegateModel:null
            currentIndex:combo.highlightedIndex; ScrollBar.vertical:ScrollBar{}
        }
        background:Rectangle {color:combo.theme.panel;radius:5;border.color:combo.theme.line}
    }
    delegate:ItemDelegate {
        id: opt
        required property int index
        width:ListView.view.width; height:24; verticalPadding:0
        contentItem:T {text:combo.label(combo.textAt(opt.index));color:opt.index===combo.currentIndex?combo.theme.blue:combo.theme.ink}
        background:Rectangle {color:opt.hovered||opt.index===combo.highlightedIndex?combo.theme.hover:combo.theme.panel}
    }
}
