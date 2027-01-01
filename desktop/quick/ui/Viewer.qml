pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs

PhotoPage {
    id: page
    width:1080;height:740
    required property string firstPath
    property var names:[]
    property int position:-1
    property bool replacing:false
    property bool emptyFolder:false
    property string directory
    property bool fullscreen:false
    property bool showInfo:false
    property bool promoting:false
    syncInterface:!promoting
    property bool restoreFull:false
    property point savedPan
    property int plotId:0
    readonly property bool plotActive:showInfo&&!promoting&&!!details.width&&photo.ready
    function updatePlot(){
        plotDelay.stop()
        plotId=0
        if(plotActive)plotDelay.start()
        else if(!promoting)bridge.refreshScope(Qt.vector4d(0,0,0,0),0,0,Qt.size(0,0),1)
    }
    onPlotActiveChanged:updatePlot()
    Timer {
        id:plotDelay;interval:110
        onTriggered:if(page.plotActive)bridge.refreshScope(Qt.vector4d(0,0,0,0),1,bridge.get("resolution",0),
                                                          plot.physicalSize,plot.dpr)
    }
    property bool awake:true
    property int revision:0
    property var colors:({})
    property real reference:203
    property real peak:0
    property bool sdr:false
    property string notice:""
    readonly property bool blocked:replacing||confirmDelete.visible||fileError.visible||bridge.transferring
    readonly property bool choosingColor:spaces.popup.visible||inputGamut.popup.visible||inputTransfer.popup.visible
    readonly property bool interactive:!promoting&&!blocked&&!quickSettings.showing&&!editMenu.visible&&!picker.visible&&!choosingColor&&!bridge.interpreting
    readonly property bool atTop:fullscreen&&(quickSettings.showing||editMenu.visible||(awake&&pointer.hovered&&pointer.point.position.y<header.height))
    readonly property bool holdBars:atTop||atBottom||previousArrow.hovered||nextArrow.hovered||
        quickSettings.showing||editMenu.visible||choosingColor||picker.visible||confirmDelete.visible||fileError.visible
    onHoldBarsChanged:{
        if(holdBars)hideBars.stop()
        else if(awake)hideBars.restart()
    }
    readonly property bool atBottom:fullscreen&&awake&&pointer.hovered&&pointer.point.position.y>height-footer.height
    readonly property int preset:current&&colors[current.key]?.version===current.version?colors[current.key].preset:0
    readonly property bool hasSource:!!current?.supported&&!!current.version&&!emptyFolder
    readonly property string photoTitle:emptyFolder?tr("No images"):current?.name||""
    readonly property bool canEdit:hasSource&&!bridge.interpreting&&!promoting&&!blocked
    readonly property string path:current?.path||""

    function openPhoto(file,scan=true){
        if(promoting||bridge.interpreting||blocked||!file)return
        const f=bridge.file(file,scan)
        if(!f.supported||!f.version){
            if(!current){
                current=f
                directory=f.path.slice(0,f.path.lastIndexOf("/")+1)
            }else{
                fileError.message=tr("Cannot open")+"  "+f.name
                fileError.open()
            }
            return false
        }
        displayPhoto(f,scan)
        return true
    }
    function displayPhoto(f,scan){
        emptyFolder=false
        if(scan){
            hit.wheelRemainder=0
            directory=f.path.slice(0,f.path.lastIndexOf("/")+1)
            names=[];position=-1
        }
        if(current?.key===f.key)++revision
        current=f
        showOriginal(!scan)
        if(scan)bridge.listSiblings(f.path)
    }
    onFp32Changed:if(!promoting&&hasSource)showOriginal(false,true)
    function showOriginal(scrolling=false,keepView=false){
        inspectDelay.stop()
        if(keepView)zoom.interrupt()
        else {
            zoom.reset()
            details={};reportScroll.contentY=0
        }
        reference=203;peak=0;sdr=false;notice=""
        photo.tiles=[]
        const key="full/"+previewId(current,preset,revision)
        bridge.expect(key)
        photo.key=key
        // Inspection can itself decode a full image. Coalesce it during rapid navigation.
        if(scrolling){
            bridge.inspect("",0,fp32)
            inspectDelay.start()
        } else bridge.inspect(path,preset,fp32)
        if(!keepView)canvas.forceActiveFocus()
    }
    function go(index){
        if(!interactive||index<0||index>=names.length||index===position)return
        if(openPhoto(directory+names[index],false))position=index
    }
    function refresh(){
        if((hasSource||emptyFolder)&&!bridge.sourceVersion(path)){
            replacing=true
            inspectDelay.stop()
            bridge.listSiblings(path)
            return
        }
        openPhoto(path)
    }
    function replaceMissing(list,slot){
        // Walk forward from the lost name, then backward. Drop stale entries as we go.
        const remaining=list.slice()
        while(remaining.length){
            const i=Math.min(slot,remaining.length-1)
            const f=bridge.replacementPhoto(directory+remaining[i])
            if(f.supported&&f.version){
                names=remaining
                position=i
                replacing=false
                displayPhoto(f,false)
                return
            }
            remaining.splice(i,1)
        }
        names=[];position=-1
        replacing=false
        showEmptyFolder()
    }
    function showEmptyFolder(){
        emptyFolder=true
        inspectDelay.stop()
        bridge.inspect("",0,fp32)
        bridge.expect("")
        photo.key="";photo.tiles=[]
        current=bridge.file(path)
        details={};notice=""
        zoom.reset()
    }
    function toggleFull(){
        if(!fullscreen)showInfo=false
        fullscreen=!fullscreen
        hideBars.stop()
        awake=!fullscreen
        bridge.setPreviewFullscreen(fullscreen)
        canvas.forceActiveFocus()
    }
    function wake(){
        awake=true
        if(!holdBars)hideBars.restart()
    }
    function enterEdit(single=true){
        if(!interactive||!canEdit)return
        if(bridge.sourceVersion(path)!==current.version){refresh();return}
        if(inspectDelay.running){
            inspectDelay.stop()
            bridge.inspect(path,preset,fp32)
        }
        restoreFull=fullscreen
        savedPan=Qt.point(photo.x,photo.y)
        if(fullscreen)toggleFull()
        zoom.interrupt()
        bridge.refreshScope(Qt.vector4d(0,0,0,0),0,0,Qt.size(0,0),1)
        promoting=true
        const state={file:current,details,key:photo.key,revision,scale:zoom.nativeScale,
                     ref:reference,peak,sdr,decode:preset?{[current.key]:colors[current.key]}:{}}
        workspace.setSource("Main.qml",{opening:state,photo:photo,single:single})
    }
    function startWorkspace(){
        names=[];colors={};details={};current=null
        bridge.enterWorkspace()
    }
    function backToViewer(){
        const editor=workspace.item
        const refreshList=editor.didSave||position<0
        const changed=current.version!==bridge.sourceVersion(path)||photo.key!=="full/"+previewId(current,preset,revision)
        appearance=editor.appearance
        details=editor.details
        reference=editor.refPeak;peak=editor.measuredPeak;sdr=editor.sourceSdr
        photo.key=String(photo.key)
        photo.mapping=Qt.vector4d(0,0,0,0)
        photo.bypass=false;photo.frame=null;photo.serial=0
        attachImage()
        workspace.source=""
        bridge.returnToViewer()
        promoting=false
        if(restoreFull)toggleFull()
        if(changed){refresh();return}
        photo.x=savedPan.x;photo.y=savedPan.y
        Qt.callLater(zoom.clampPan)
        if(refreshList){names=[];position=-1;bridge.listSiblings(path)}
        canvas.forceActiveFocus()
    }
    function attachImage(){
        photo.parent=canvas
        photo.showError=false
        photo.scale=Qt.binding(()=>zoom.zoom)
        photo.fp32=Qt.binding(()=>page.fp32)
    }
    Component.onCompleted:{
        attachImage()
        openPhoto(firstPath)
    }
    Binding {
        target:page.Window.window;property:"title";when:!!page.Window.window&&!page.promoting
        value:page.photoTitle+" — HDR Bridge"
    }
    Binding {
        target:bridge.updates;property:"blocked";when:!page.promoting
        value:quickSettings.showing||page.fullscreen||page.blocked||picker.visible||page.choosingColor||bridge.interpreting
    }
    Connections {
        target:page.Window.window;enabled:!page.promoting
        function onClosing(close){if(bridge.transferring)close.accepted=false}
    }
    Connections {
        target:bridge;enabled:!page.promoting
        function onSiblings(list,index,slot){
            if(page.replacing)page.replaceMissing(list,slot)
            else {page.names=list;page.position=index}
        }
        function onRecycleFinished(file,error){
            if(file!==page.path)return
            if(error){fileError.message=error;fileError.open()}
            else page.refresh()
        }
        function onScopeReady(ticket){if(page.plotActive)page.plotId=ticket}
        function onInspected(file,fields){if(file===page.path)page.details=fields}
        function onMeasured(ref,p,isSdr,tiles){
            page.reference=ref;page.peak=p;page.sdr=isSdr;page.photo.tiles=tiles
            if(page.plotActive)page.updatePlot()
        }
        function onInterpreted(changes){
            if(!changes.length){page.notice=page.tr("Inspection failed");return}
            const f=changes[0].file
            const next=Object.assign({},page.colors)
            next[f.key]={preset:changes[0].preset,version:f.version,size:f.size,stamp:f.stamp}
            page.colors=next
            page.showOriginal()
        }
    }
    Loader {
        id:workspace;anchors.fill:parent;focus:true
        onLoaded:{
            page.photo.showError=true
            if(item.single)bridge.editSingle(page.current.name)
            else page.startWorkspace()
        }
        onStatusChanged:if(status===Loader.Error){page.promoting=false;page.notice=page.tr("Cannot open")}
    }
    Connections {
        target:workspace.item
        function onReturnRequested(){page.backToViewer()}
        function onWorkspaceRequested(){page.startWorkspace()}
    }
    FileDialog {
        id:picker;fileMode:FileDialog.OpenFile;nameFilters:page.imageFilters
        onAccepted:page.openPhoto(bridge.local(selectedFile))
    }
    Timer {id:hideBars;interval:1800;onTriggered:if(!page.holdBars)page.awake=false}
    Timer {id:inspectDelay;interval:65;onTriggered:bridge.inspect(page.path,page.preset,page.fp32)}
    PhotoZoom {id:zoom;image:page.photo;sourceWidth:page.details.width||0;enabled:!page.promoting}
    Shortcut {sequence:"Left";enabled:page.interactive;onActivated:page.go(page.position-1)}
    Shortcut {sequence:"Right";enabled:page.interactive;onActivated:page.go(page.position+1)}
    Shortcut {sequence:"Home";enabled:page.interactive;onActivated:page.go(0)}
    Shortcut {sequence:"End";enabled:page.interactive;onActivated:page.go(page.names.length-1)}
    Shortcut {sequence:"Ctrl+O";enabled:page.interactive;onActivated:picker.open()}
    Shortcut {sequence:"Ctrl+E";enabled:page.interactive;autoRepeat:false;onActivated:page.enterEdit()}
    Shortcut {sequence:"Ctrl+C";enabled:page.interactive&&page.hasSource&&!report.selectedText.length&&!signalsText.selectedText.length;onActivated:bridge.copy([page.path],false)}
    Shortcut {sequences:["Ctrl+Return","Ctrl+Enter","Alt+Return","Alt+Enter","I"];enabled:page.interactive;autoRepeat:false;onActivated:page.showInfo=!page.showInfo}
    Shortcut {sequence:"F5";enabled:page.interactive;autoRepeat:false;onActivated:page.refresh()}
    Shortcut {sequence:"Delete";enabled:page.interactive&&page.canEdit;autoRepeat:false;onActivated:confirmDelete.ask()}
    Shortcut {sequence:"F11";enabled:page.interactive;autoRepeat:false;onActivated:page.toggleFull()}
    Shortcut {
        sequence:"Escape";enabled:page.interactive;autoRepeat:false
        onActivated:{
            if(page.showInfo)page.showInfo=false
            else if(page.fullscreen)page.toggleFull()
            else page.Window.window.close()
        }
    }
    component InputChoice:PhotoChoice {
        id:choice
        required property int acceptedIndex
        signal chosen(int index)
        theme:page;translateOptions:true
        Layout.fillWidth:true;Layout.preferredHeight:32
        currentIndex:acceptedIndex
        onActivated:i=>{
            // Keep showing the last validated interpretation until the new one succeeds.
            currentIndex=Qt.binding(()=>choice.acceptedIndex)
            chosen(i)
        }
    }
    function applyInput(index){
        if(hasSource&&index!==preset)
            bridge.interpret([{path,preset:index,version:current.version}],fp32)
    }
    component Caption:Text {
        color:page.ink;font.family:page.typeface(text);font.pixelSize:14
        textFormat:Text.PlainText;elide:Text.ElideRight;verticalAlignment:Text.AlignVCenter
    }
    component ActionButton:Button {
        id:button
        Keys.onPressed:e=>page.buttonKey(button,e)
        property string iconName:""
        property bool label:false
        property bool highlight:false
        property bool primary:false
        property bool joinLeft:false
        property bool joinRight:false
        property string hint:text
        implicitHeight:32;implicitWidth:label?contentItem.implicitWidth+22:34
        padding:0;opacity:enabled?1:.42
        ToolTip.visible:hovered&&!!hint;ToolTip.text:hint;ToolTip.delay:500
        background:Rectangle {
            radius:6
            topLeftRadius:button.joinLeft?0:radius;bottomLeftRadius:topLeftRadius
            topRightRadius:button.joinRight?0:radius;bottomRightRadius:topRightRadius
            color:button.down?page.selected:button.primary?page.blue:button.hovered?page.hover:button.highlight?page.selected:"transparent"
            border.width:button.visualFocus||(button.activeFocus&&page.blocked)?2:0
            border.color:button.primary?page.ink:page.blue
        }
        contentItem:Item {
            implicitWidth:row.implicitWidth
            Row {
                id:row;anchors.centerIn:parent;spacing:7
                Glyph {
                    visible:!!button.iconName;width:22;height:22
                    icon:button.iconName;pen:button.primary&&!button.down?page.base:button.highlight?page.blue:page.ink
                }
                Caption {
                    height:22;visible:button.label;text:button.text
                    font.bold:button.primary;color:button.primary&&!button.down?page.base:page.ink
                }
            }
        }
    }
    component ViewerDialog:Popup {
        required property Item initialButton
        onOpened:initialButton.forceActiveFocus(Qt.TabFocusReason)
        parent:Overlay.overlay;anchors.centerIn:parent
        width:Math.min(420,page.width-32);padding:18;modal:true;focus:true
        closePolicy:Popup.CloseOnEscape
        background:Rectangle {radius:9;color:page.panel;border.color:page.line}
        Overlay.modal:Rectangle {color:Qt.rgba(0,0,0,.42)}
        onClosed:canvas.forceActiveFocus()
    }
    ViewerDialog {
        id:confirmDelete
        initialButton:cancelDelete
        property var file:null
        function ask(){
            if(!page.interactive||!page.canEdit)return
            file=page.current
            open()
        }
        contentItem:ColumnLayout {
            spacing:12
            Caption {
                Layout.fillWidth:true;wrapMode:Text.Wrap;elide:Text.ElideNone
                text:page.tr("Move this photo to the Recycle Bin?");font.bold:true;font.pixelSize:16
            }
            Caption {Layout.fillWidth:true;text:confirmDelete.file?.name||"";elide:Text.ElideMiddle}
            Caption {Layout.fillWidth:true;text:page.directory;color:page.muted;elide:Text.ElideMiddle;font.pixelSize:13}
            RowLayout {
                Layout.alignment:Qt.AlignRight;Layout.topMargin:4
                id:deleteActions
                Keys.onPressed:e=>page.actionKey(deleteActions,e)
                ActionButton {id:cancelDelete;text:page.tr("Cancel");label:true;onClicked:confirmDelete.close()}
                ActionButton {
                    id:acceptDelete;text:page.tr("Move to Recycle Bin");label:true
                    onClicked:{
                        const f=confirmDelete.file
                        confirmDelete.close()
                        if(f.key===page.current?.key)bridge.recyclePhoto(f.path,f.version)
                    }
                }
            }
        }
    }
    ViewerDialog {
        id:fileError
        initialButton:acknowledgeError
        property string message
        contentItem:ColumnLayout {
            spacing:12
            Caption {Layout.fillWidth:true;wrapMode:Text.Wrap;elide:Text.ElideNone;text:fileError.message}
            ActionButton {id:acknowledgeError;Layout.alignment:Qt.AlignRight;text:page.tr("OK");label:true;onClicked:fileError.close()}
        }
    }
    Item {
        id:browser;anchors.fill:parent;visible:!page.promoting;enabled:visible&&!page.blocked
        HoverHandler {id:pointer;onPointChanged:page.wake()}
        DropArea {
            anchors.fill:parent;enabled:page.interactive
            onDropped:drop=>{
                if(drop.urls.length===1)page.openPhoto(bridge.local(drop.urls[0]))
            }
        }
        Rectangle {
            id:viewport
            width:sidebar.x
            y:page.fullscreen?0:header.height
            height:parent.height-(page.fullscreen?0:header.height+footer.height)
            color:"black";clip:true
            Item {id:canvas;anchors.fill:parent}
            MouseArea {
                id:hit;anchors.fill:parent;hoverEnabled:true
                drag.target:zoom.zoom>1?page.photo:null
                drag.onActiveChanged:if(drag.active)zoom.interrupt()
                onPositionChanged:if(drag.active)zoom.clampPan()
                onPressed:canvas.forceActiveFocus()
                onDoubleClicked:e=>zoom.toggle(e.x,e.y)
                property int wheelRemainder:0
                Timer {id:wheelIdle;interval:350;onTriggered:hit.wheelRemainder=0}
                onWheel:e=>{
                    const delta=e.angleDelta.y
                    if(!delta||!page.interactive)return
                    if(e.modifiers&Qt.ControlModifier){
                        wheelRemainder=0
                        zoom.wheel(delta,e.x,e.y)
                        return
                    }
                    if(page.position<0)return
                    if(wheelRemainder*delta<0)wheelRemainder=0
                    wheelRemainder+=delta
                    wheelIdle.restart()
                    const steps=Math.trunc(wheelRemainder/120)
                    if(!steps)return
                    wheelRemainder-=steps*120
                    page.go(Math.max(0,Math.min(page.names.length-1,page.position-steps)))
                }
            }
            Caption {
                anchors.centerIn:parent;visible:!page.hasSource||page.photo.failed
                width:parent.width-48;horizontalAlignment:Text.AlignHCenter;wrapMode:Text.Wrap
                color:page.shade("c0c7d1");text:page.emptyFolder?page.tr("No images"):page.tr("Cannot open")+"  "+(page.current?.name||"")+"\n"+(page.details.error||"")
            }
            component Arrow:ActionButton {
                required property int step
                hoverEnabled:true
                x:step<0?14:parent.width-width-14;anchors.verticalCenter:parent.verticalCenter
                width:40;height:54
                iconName:step<0?"left":"right";text:page.tr(step<0?"Previous photo":"Next photo")
                visible:page.position>=0&&page.position+step>=0&&page.position+step<page.names.length
                enabled:page.interactive&&opacity>.1
                opacity:page.awake&&!hit.pressed&&pointer.hovered&&
                    (step<0?pointer.point.position.x<viewport.width*.25:pointer.point.position.x>viewport.width*.75)?1:0
                Behavior on opacity {NumberAnimation {duration:120}}
                background:Rectangle {radius:8;color:parent.hovered?page.hover:page.panel;opacity:.86}
                onClicked:page.go(page.position+step)
            }
            Arrow {id:previousArrow;step:-1}
            Arrow {id:nextArrow;step:1}
        }
        Rectangle {
            id:sidebar
            // Keep the report at its final width throughout the slide to avoid reflow.
            property real reveal:page.showInfo?1:0
            Behavior on reveal {NumberAnimation {duration:190;easing.type:Easing.OutCubic}}
            width:Math.min(348,parent.width*.48)
            x:parent.width-Math.round(width*reveal)
            y:page.fullscreen?0:header.height
            height:parent.height-(page.fullscreen?0:header.height+footer.height)
            visible:reveal>0;enabled:page.showInfo;color:page.base
            ColumnLayout {
                anchors.fill:parent;anchors.margins:12;spacing:8
                RowLayout {
                    Caption {Layout.fillWidth:true;font.bold:true;text:page.tr("Details")}
                    ActionButton {iconName:"close";text:page.tr("Close");onClicked:page.showInfo=false}
                }
                GridLayout {
                    Layout.fillWidth:true;columns:2;uniformCellWidths:true;columnSpacing:8;rowSpacing:5
                    visible:!!page.details.width&&!page.details.gainMapPresent&&page.details.colorModel!=="CMYK"
                    enabled:!bridge.interpreting
                    Caption {Layout.columnSpan:2;Layout.fillWidth:true;color:page.muted;text:page.tr("Input color space")}
                    InputChoice {
                        id:spaces;Layout.columnSpan:2;model:bridge.presets
                        acceptedIndex:page.preset<count?page.preset:-1
                        displayText:currentIndex>=0?label(currentText):inputGamut.displayText+" / "+inputTransfer.displayText
                        onChosen:i=>page.applyInput(i)
                    }
                    Caption {Layout.fillWidth:true;color:page.muted;text:page.tr("Color gamut")}
                    Caption {Layout.fillWidth:true;color:page.muted;text:page.tr("Transfer function")}
                    InputChoice {
                        id:inputGamut;model:bridge.choices(true)
                        acceptedIndex:bridge.componentFor(page.preset,true)
                        onChosen:i=>page.applyInput(bridge.presetFor(i,inputTransfer.acceptedIndex))
                    }
                    InputChoice {
                        id:inputTransfer;model:bridge.choices(false)
                        acceptedIndex:bridge.componentFor(page.preset,false)
                        onChosen:i=>page.applyInput(bridge.presetFor(inputGamut.acceptedIndex,i))
                    }
                }
                Caption {visible:!!text;color:page.warningColor;text:page.notice;Layout.fillWidth:true}
                Flickable {
                    id:reportScroll;Layout.fillWidth:true;Layout.fillHeight:true;clip:true
                    boundsBehavior:Flickable.StopAtBounds;contentHeight:reportBody.height
                    ScrollBar.vertical:ScrollBar {}
                    Column {
                        id:reportBody;width:reportScroll.width-12;spacing:6
                        TextEdit {
                            id:report;width:parent.width;readOnly:true;selectByMouse:true
                            textFormat:TextEdit.RichText;wrapMode:TextEdit.Wrap
                            text:sidebar.visible&&page.hasSource?page.formattedReport("beforeHistogram"):""
                            selectionColor:page.selected;selectedTextColor:page.ink
                        }
                        Rectangle {
                            visible:!!page.details.width
                            width:parent.width;height:Math.round(width*.55);color:page.shade("101114")
                            SrgbImage {
                                id:plot
                                readonly property real dpr:Screen.devicePixelRatio
                                readonly property size physicalSize:Qt.size(Math.round(parent.width*dpr),Math.round(parent.height*dpr))
                                width:physicalSize.width/dpr;height:physicalSize.height/dpr
                                onPhysicalSizeChanged:if(page.plotActive)page.updatePlot()
                                source:page.plotId?"image://tools/scope/"+page.plotId:""
                                cache:false;smoothImage:false;gamma:2.2
                            }
                        }
                        TextEdit {
                            id:signalsText;width:parent.width;visible:!!page.details.width;topPadding:6
                            readOnly:true;selectByMouse:true;textFormat:TextEdit.RichText;wrapMode:TextEdit.Wrap
                            text:visible?page.formattedReport("signals"):""
                            selectionColor:page.selected;selectedTextColor:page.ink
                        }
                    }
                }
            }
        }
        Rectangle {
            id:header;width:parent.width;height:48;visible:!page.fullscreen||page.atTop;color:page.panel
            RowLayout {
                anchors.fill:parent;anchors.leftMargin:12;anchors.rightMargin:12;spacing:5
                ActionButton {iconName:"open";text:page.tr("Open");hint:text+"  Ctrl+O";label:page.width>670;enabled:page.interactive;onClicked:picker.open()}
                ActionButton {iconName:"folder";text:page.tr("Open containing folder");onClicked:if(page.emptyFolder)bridge.open(page.directory);else bridge.reveal(page.path)}
                ActionButton {iconName:"copy";enabled:page.hasSource;text:page.tr("Copy")+"  Ctrl+C";onClicked:bridge.copy([page.path],false)}
                ActionButton {iconName:"trash";text:page.tr("Move to Recycle Bin")+"  Del";enabled:page.canEdit;onClicked:confirmDelete.ask()}
                Caption {id:headerTitle;Layout.fillWidth:true;horizontalAlignment:Text.AlignHCenter;text:page.fullscreen?page.photoTitle:""}
                QuickSettings {id:quickSettings;host:page}
                ActionButton {iconName:"info";highlight:page.showInfo;text:page.tr("Details");hint:text+"  Ctrl+Enter";label:page.width>670;onClicked:page.showInfo=!page.showInfo}
                Row {
                    enabled:page.canEdit
                    ActionButton {
                        id:editButton;iconName:"pencil";label:true;primary:true;joinRight:true
                        text:page.tr("Edit");hint:page.tr("Edit photo")+"  Ctrl+E"
                        property bool direct:false
                        onPressed:direct=bridge.ctrlDown()
                        onClicked:page.enterEdit(!direct)
                    }
                    Rectangle {width:1;height:32;color:page.selected}
                    ActionButton {
                        id:editArrow;width:28;primary:true;joinLeft:true;iconName:"down";text:page.tr("Edit")
                        onClicked:editMenu.open()
                        Popup {
                            onOpened:photoOption.forceActiveFocus(Qt.TabFocusReason)
                            id:editMenu;y:parent.height+5;x:parent.width-width;padding:5;focus:true
                            background:Rectangle {radius:7;color:page.panel;border.color:page.line}
                            contentItem:Column {
                                component Option:Button {
                                    id:option
                                    Keys.onPressed:e=>{
                                        if(e.modifiers&~Qt.KeypadModifier)return
                                        if(e.key===Qt.Key_Up||e.key===Qt.Key_Down){
                                            (single?workspaceOption:photoOption).forceActiveFocus(Qt.TabFocusReason)
                                            e.accepted=true
                                        }else if(e.key===Qt.Key_Home||e.key===Qt.Key_End){
                                            (e.key===Qt.Key_Home?photoOption:workspaceOption).forceActiveFocus(Qt.TabFocusReason)
                                            e.accepted=true
                                        }else page.buttonKey(option,e)
                                    }
                                    required property bool single
                                    width:Math.max(225,photoOption.implicitWidth,workspaceOption.implicitWidth);height:36
                                    hoverEnabled:true
                                    onHoveredChanged:if(hovered&&editMenu.opened)forceActiveFocus(Qt.MouseFocusReason)
                                    background:Rectangle {radius:4;color:option.activeFocus?page.hover:"transparent"}
                                    contentItem:RowLayout {
                                        spacing:18
                                        Caption {text:option.text;Layout.fillWidth:true}
                                        Caption {text:option.single?"Ctrl+E":page.tr("Ctrl+Click");color:page.muted;font.pixelSize:12}
                                    }
                                    onClicked:{editMenu.close();page.enterEdit(single)}
                                }
                                Option {id:photoOption;single:true;text:page.tr("Edit photo")}
                                Option {id:workspaceOption;single:false;text:page.tr("Open in workspace")}
                            }
                        }
                    }
                }
            }
        }
        Rectangle {
            id:footer;anchors.bottom:parent.bottom;width:parent.width;height:44;visible:!page.fullscreen||page.atBottom;color:page.panel
            RowLayout {
                anchors.fill:parent;anchors.leftMargin:16;anchors.rightMargin:10;spacing:4
                Caption {visible:page.position>=0;text:(page.position+1)+" / "+page.names.length;Layout.rightMargin:12}
                Caption {
                    visible:page.width>780&&!!page.details.width;color:page.muted
                    text:(page.details.width||0)+" × "+(page.details.height||0);Layout.rightMargin:10
                }
                Caption {
                    visible:page.width>560&&page.photo.ready
                    text:page.sdr?"SDR":page.details.gainMapPresent?page.tr("HDR gain map"):"HDR"
                    color:page.sdr?page.muted:page.blue
                }
                Caption {
                    visible:page.width>700;color:page.muted;Layout.leftMargin:6
                    text:"·  "+page.tr(bridge.hdr?"HDR output":"SDR output")
                }
                Item {Layout.fillWidth:true}
                ActionButton {iconName:"minus";text:page.tr("Zoom out");enabled:zoom.available;onClicked:zoom.wheel(-120,page.photo.width/2,page.photo.height/2)}
                ActionButton {
                    Layout.preferredWidth:76;label:true;enabled:zoom.available
                    text:zoom.available?Number(((zoom.nativeScale||zoom.fitScale)*100).toFixed(1))+"%":"—"
                    hint:fitToggle.text;onClicked:fitToggle.click()
                }
                ActionButton {iconName:"plus";text:page.tr("Zoom in");enabled:zoom.available;onClicked:zoom.wheel(120,page.photo.width/2,page.photo.height/2)}
                ActionButton {
                    id:fitToggle;enabled:zoom.available
                    text:zoom.target?page.tr("Fit"):"100%"
                    iconName:zoom.target?"fit":"actual"
                    onClicked:zoom.toggle(page.photo.width/2,page.photo.height/2)
                }
                ActionButton {id:fullscreenButton;iconName:page.fullscreen?"exitFull":"full";text:page.tr("Full screen")+"  F11";onClicked:page.toggleFull()}
            }
        }
    }
}
