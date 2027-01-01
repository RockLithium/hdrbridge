pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts

Button {
    id:button
    required property PhotoPage host
    readonly property bool showing:panel.visible
    implicitWidth:34;implicitHeight:32;padding:0
    text:host.tr("Settings")
    ToolTip.visible:hovered&&!showing;ToolTip.text:text;ToolTip.delay:500
    Keys.onPressed:event=>host.buttonKey(button,event)
    background:Rectangle {
        radius:6;color:button.showing||button.down?button.host.selected:button.hovered?button.host.hover:"transparent"
        border.width:button.visualFocus?2:0;border.color:button.host.blue
    }
    contentItem:Item {
        Glyph {anchors.centerIn:parent;width:22;height:22;icon:"settings";pen:button.showing?button.host.blue:button.host.ink}
    }
    onClicked:panel.open()
    component LabelText:Text {
        font.family:button.host.typeface(text);font.pixelSize:14;color:button.host.ink
        textFormat:Text.PlainText;verticalAlignment:Text.AlignVCenter
        Layout.fillWidth:true;wrapMode:Text.Wrap
    }
    component Setting:PhotoChoice {
        theme:button.host
        Layout.preferredWidth:152
        Accessible.name:description
        required property string description
    }
    Popup {
        id:panel
        x:button.width-width;y:button.height+5;margins:8
        width:324;padding:16;modal:true;dim:false;focus:true
        closePolicy:Popup.CloseOnEscape|Popup.CloseOnPressOutside
        onOpened:languageChoice.forceActiveFocus(Qt.TabFocusReason)
        background:Rectangle {radius:8;color:button.host.panel;border.color:button.host.line}
        contentItem:GridLayout {
            columns:2;columnSpacing:12;rowSpacing:10
            LabelText {Layout.columnSpan:2;text:button.text;font.pixelSize:16;font.bold:true}
            LabelText {id:languageLabel;text:button.host.tr("Language")}
            Setting {
                id:languageChoice;description:languageLabel.text
                model:button.host.languages;currentIndex:bridge.language
                onActivated:index=>{
                    bridge.language=index
                    bridge.put("language",index)
                }
            }
            LabelText {id:appearanceLabel;text:button.host.tr("Appearance")}
            Setting {
                id:appearanceChoice;description:appearanceLabel.text
                translateOptions:true;model:button.host.appearances;currentIndex:button.host.appearance
                onActivated:index=>{
                    button.host.appearance=index
                    bridge.put("appearance",index)
                }
            }
            Rectangle {Layout.columnSpan:2;Layout.fillWidth:true;implicitHeight:1;color:button.host.line}
            LabelText {id:formatLabel;text:button.host.tr("Working format")}
            Setting {
                id:formatChoice;description:formatLabel.text
                enabled:!bridge.busy&&!bridge.interpreting&&!bridge.transferring
                model:button.host.workingFormats;currentIndex:bridge.fp32?1:0
                onActivated:index=>bridge.setWorkingFormat(index===1)
            }
        }
    }
}
