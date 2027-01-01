pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Layouts
import QtQuick.Dialogs

PhotoPage {
    id: app
    property var opening:null
    property bool single:false
    syncInterface:!settings.visible
    property bool leaving:false
    property string saveError:""
    property string savedPath:""
    property bool didSave:false
    signal returnRequested()
    signal workspaceRequested()
    function openWorkspace(){
        if(!single||inputPending||bridge.busy||dialogOpen)return
        app.forceActiveFocus()
        syncSources([current])
        single=false
        choosePage(true)
        openingFolder=bridge.parentOf(current.path)
        bridge.browse(openingFolder)
        media.forceActiveFocus()
        workspaceRequested()
    }
    function returnToViewer(){
        if(!single||inputPending||bridge.busy||dialogOpen||peek)return
        magnifier.interrupt()
        leaving=true
        Qt.callLater(returnRequested)
    }
    width: 1280; height: 720
    readonly property bool inputPending:bridge.transferring||bridge.interpreting
    readonly property bool dialogOpen:quickSettings.showing||saveDialog.visible||settings.visible||frame.visible||interpret.visible||confirm.visible||
        updatePrompt.visible||picker.visible||destination.visible||resetOutputs.visible||resetPrefs.visible||
        savePrefs.visible||busyClose.visible||editClose.visible||context.visible
    readonly property bool workspaceInput:!single&&!dialogOpen&&!peek&&!bridge.updates.locked
    readonly property bool preserveSelection:!workspaceInput||editing>=0||textFocus||!!openChoice||dragging||!!dragVersions
    property var openChoice:null
    enabled:!bridge.updates.locked
    Binding {
        target:bridge.updates;property:"blocked"
        value:app.inputPending||bridge.busy||app.editing>=0||app.dialogOpen||app.peek
    }
    Connections {
        target:bridge.updates
        function onAvailable(){
            if(bridge.busy)app.log(app.tr("Update available: ")+bridge.updates.version+app.tr(". Click the version to download."))
        }
        function onPrompt() {
            updatePrompt.question=true
            updatePrompt.message=updatePrompt.questionText(bridge.updates.ready,bridge.updates.portable,bridge.updates.version)
            updatePrompt.open()
        }
        function onNotice(message) {updatePrompt.question=false;updatePrompt.message=bridge.updateMessage(message);updatePrompt.open()}
        function onDeferred(){app.log(app.tr("Update ready. Click the version when idle to install."))}
    }
    Sheet {
        initialButton:updatePrompt.question?cancelUpdate:acceptUpdate
        id:updatePrompt
        width:430
        property string message
        property bool question
        function questionText(ready,portable,version){
            const release=app.tr("Version ")+version
            if(portable)return release+app.tr(" is available. Open GitHub Releases to download the portable ZIP?")
            const action=ready?app.tr("Install the update and restart HDR Bridge?"):release+app.tr(" is available. Download and install it?")
            return action+"\n\n"+app.tr("All HDR Bridge windows will close. Unsaved edits will be lost.")
        }
        ColumnLayout {
            width:parent.width;spacing:12
            Title{text:app.tr("Update check")}
            T {Layout.fillWidth:true;wrapMode:Text.Wrap;text:updatePrompt.message}
            Actions {
                Layout.alignment:Qt.AlignRight
                Btn {id:cancelUpdate;visible:updatePrompt.question;text:app.tr("Cancel");onClicked:updatePrompt.close()}
                Btn {id:acceptUpdate;text:app.tr("OK");primary:true;onClicked:{
                    updatePrompt.close()
                    if(!updatePrompt.question)return
                    if(settings.visible&&!bridge.updates.portable)settings.requestClose(false,true)
                    else Qt.callLater(()=>bridge.updates.accept())
                }}
            }
        }
    }
    property bool edit: false
    property bool peek: false
    property bool poolActive: false
    property string folder: ""
    readonly property bool atComputer:folder==="computer:"
    property var files: []
    property var pool: []
    property var chosen: []
    property var inspectionErrors: ({})
    function inspectionError(f){
        const error=inspectionErrors[f.key]
        return error&&error.stamp===f.stamp&&error.size===f.size&&error.preset===inputPreset(f)?error.message:""
    }
    readonly property bool allFailed:images.length>0&&images.every(f=>!!inspectionError(f))
    function inspectCurrent(){
        if(current&&inspectionErrors[current.key]){
            const errors=Object.assign({},inspectionErrors)
            delete errors[current.key]
            inspectionErrors=errors
        }
        details={}
        bridge.inspect(current&&!current.dir?current.path:"",inputPreset(current),workingFloat)
    }
    property int editing:-1
    property var saved:null
    property var taskDraft:({})
    property string taskPath:""
    property var formats:({})
    property int resolutionMode:bridge.get("resolution",0)
    property var drafts: ({})
    property var decode: ({})
    property var history: []
    property int historyIndex: -1
    property string lastEdited: ""
    readonly property var jobs: bridge.jobs
    property string ready:tr("Ready. Detailed conversion activity appears here.")
    property real refPeak: 203
    property real measuredPeak: 0
    property bool sourceSdr:false
    property int revision: 0
    readonly property var cleanDraft: ({style:1,mult:1, target:0, follow:0.5, boost:0, frame:0, bg:0, camera:true, parameters:true, caption:"", params:""})
    property var defaultDraft:Object.assign({},cleanDraft,JSON.parse(bridge.get("frame","{}")))
    function compatibleBackground(style,bg) {
        return style===3 ? bg>=1&&bg<=4 : style===4 ? bg===0 : bg>=0&&bg<=2
    }
    function backgrounds(style){return style===3?[app.tr("White"),app.tr("Charcoal"),app.tr("Light blur"),app.tr("Dark blur")]:[app.tr("Blur"),app.tr("White"),app.tr("Charcoal")]}
    property bool browserFrame:false
    readonly property var browserDraft:Object.assign({},defaultDraft,{frame:browserFrame?defaultDraft.style:0})
    function storeFrame(d) {
        const prefs={style:d.style,bg:d.bg,camera:d.camera,parameters:d.parameters,variants:d.variants||{}}
        bridge.put("frame",JSON.stringify(prefs))
        defaultDraft=Object.assign({},cleanDraft,prefs)
    }
    function lightValues(d) {
        return {mult:d.mult,target:d.target,absolute:!!d.absolute,follow:d.follow,boost:d.boost}
    }
    function photoDraft(saved) {
        if(!saved)return defaultDraft
        return saved.frame?saved:Object.assign({},defaultDraft,saved)
    }
    readonly property var draft: editing>=0?taskDraft:!poolActive ? browserDraft : photoDraft(current && drafts[current.key])
    readonly property bool workingFloat:fp32
    onWorkingFloatChanged:{
        inspectionErrors={}
        if(current&&!current.dir)inspectCurrent()
    }
    readonly property real target: draft.absolute||draft.target ? draft.target : Math.min(workingFloat?3.4028234e38:10000,refPeak*draft.mult)
    readonly property real multiplier:draft.absolute||draft.target?target/Math.max(refPeak,1e-9):draft.mult
    function brightness(value,ratio=false){
        if(value>=1e6){
            const parts=value.toExponential(2).split("e+")
            return Number(parts[0])+"E+"+parts[1].padStart(2,"0")
        }
        if(ratio)return value.toFixed(2)
        return value>0&&value<1?String(Number(value.toPrecision(3))):value.toFixed(0)
    }
    property bool bypassLight:false
    property bool bypassColor:false
    readonly property vector4d mapping: Qt.vector4d(refPeak,bypassLight?refPeak:target,draft.follow,bypassColor?0:draft.boost)
    readonly property var active: poolActive ? media : disk
    readonly property var images: chosen.filter(f=>!f.dir)
    readonly property bool mixedFrames: poolActive && editing<0 && images.length>1 &&
        images.some(f=>!!drafts[f.key]?.frame!==!!draft.frame)
    readonly property string previewKey: (edit || peek) && current && !current.dir ? "full/"+imageId(current) : ""
    onPreviewKeyChanged: {
        if(opening && opening.key===previewKey)return
        refPeak=203; measuredPeak=0
        photo.tiles=[]
        viewer.geometry=null; viewer.scopeId=0; viewer.pin=null
        bridge.expect(previewKey)
        if(single)magnifier.interrupt()
        else viewer.reset()
    }
    function inputPreset(f) {
        if(!f)return 0
        if(editing>=0&&f.path===taskPath)return bridge.recipe(editing).preset||0
        const entry=decode[f.key]
        return entry && entry.stamp===f.stamp && entry.size===f.size ? entry.preset : 0
    }
    function syncSources(targets,inspect=true) {
        const versions=new Map(), changed=new Map()
        for(const f of targets) {
            if(f.dir || versions.has(f.key))continue
            const fresh=bridge.file(f.path,false), version=fresh.version
            versions.set(f.key,version)
            if(!version) {
                if(f.stamp!==fresh.stamp || f.size!==fresh.size)changed.set(f.key,fresh)
                continue
            }
            if(f.stamp!==fresh.stamp || f.size!==fresh.size || (f.version && f.version!==version) ||
               (drafts[f.key] && drafts[f.key].sourceVersion!==version) ||
               (decode[f.key] && decode[f.key].version!==version))changed.set(f.key,fresh)
        }
        if(!changed.size)return versions
        const edits=Object.assign({},drafts), colors=Object.assign({},decode), errors=Object.assign({},inspectionErrors)
        for(const [key,f] of changed) {
            if(f.version && edits[key]?.sourceVersion!==f.version)delete edits[key]
            if(f.version && colors[key]?.version!==f.version)delete colors[key]
            delete errors[key]
        }
        drafts=edits
        decode=colors
        inspectionErrors=errors
        const update=f=>changed.get(f.key)||f
        pool=pool.map(update)
        files=files.map(update)
        chosen=chosen.map(update)
        if(current && changed.has(current.key)){
            current=update(current)
            if(inspect)inspectCurrent()
        }
        return versions
    }
    function imageId(f) { return previewId(f,inputPreset(f),revision) }
    function updatePreview() { if(previewKey&&!leaving)Qt.callLater(viewer.sync) }
    onDraftChanged:updatePreview()
    onResolutionModeChanged:updatePreview()
    Connections {
        target:app.Window.window
        function onClosing(close) {
            if(bridge.transferring){close.accepted=false;app.log(app.tr("File operation in progress"))}
            else if(settings.visible){close.accepted=false;settings.requestClose(true)}
            else if(bridge.busy){close.accepted=false;busyClose.open()}
            else if(app.editing>=0){close.accepted=false;editClose.open()}
            else app.saveFormats()
        }
    }
    Sheet {
        initialButton:cancelStop
        id:busyClose
        ColumnLayout {
            width:parent.width
            Title {text:app.tr("Stop conversion?")}
            Actions {
                Layout.alignment:Qt.AlignRight
                Btn{id:cancelStop;text:app.tr("Cancel");onClicked:busyClose.close()}
                Btn{text:app.tr("Stop");onClicked:{bridge.cancel();busyClose.close()}}
            }
        }
    }
    Sheet {
        initialButton:cancelDiscard
        id:editClose
        ColumnLayout {
            width:parent.width
            Title {text:app.tr("Discard task edits?")}
            Actions {
                Layout.alignment:Qt.AlignRight
                Btn{id:cancelDiscard;text:app.tr("Cancel");onClicked:editClose.close()}
                Btn{text:app.tr("Discard");onClicked:{app.finishEdit();editClose.close();app.Window.window.close()}}
            }
        }
    }
    function log(line) {
        activity.append(line)
        Qt.callLater(()=>activityScroll.contentY=Math.max(0,activity.height-activityScroll.height))
    }
    function toggleFrame(){
        const enable=!draft.frame
        setDraft(d=>({frame:enable?d.style:0}))
    }
    function adjusted(d) {
        return !!d && (!!d.absolute || !!d.target || d.mult!==1 || d.follow!==.5 || d.boost!==0)
    }
    function resetAdjustments() {
        setDraft({mult:1,follow:0.5,target:0,absolute:false,boost:0})
    }
    property var dragVersions:null
    onChosenChanged:dragVersions=null
    function setDraft(changes) {
        function apply(d) {
            const patch=typeof changes==="function"?changes(d):changes
            if(!patch)return null
            if("bg" in patch && !("frame" in patch) &&
               (!d.frame || d.frame===4 || !compatibleBackground(d.frame,patch.bg)))return null
            const next=Object.assign({},d,patch)
            if(d.frame && patch.frame===0)return Object.assign({},defaultDraft,lightValues(next))
            if(next.frame)next.style=next.frame
            if(!compatibleBackground(next.style,next.bg))next.bg=next.style===3?1:0
            return next
        }
        if(editing>=0){taskDraft=apply(taskDraft)||taskDraft;return taskDraft}
        if(!poolActive) {
            const next=apply(browserDraft)
            if(next)browserFrame=!!next.frame
            return next
        }
        if(!current)return null
        const versions=dragVersions||syncSources(images)
        const obj=Object.assign({},drafts)
        let activeDraft=null
        for(const f of images) {
            const sourceVersion=versions.get(f.key)
            if(!sourceVersion)continue
            const d=apply(photoDraft(obj[f.key]))
            if(!d)continue
            if(f.key===current.key)activeDraft=d
            if(!adjusted(d)&&!d.frame&&!d.caption&&!d.params)delete obj[f.key]
            else {
                // While Frame is off, keep new text edits but inherit the live frame defaults.
                const saved=d.frame?d:Object.assign(lightValues(d),{caption:d.caption,params:d.params})
                saved.sourceVersion=sourceVersion
                obj[f.key]=saved
            }
        }
        drafts=obj
        return activeDraft
    }
    function select(list,isPool,focusItem) {
        const next=focusItem && list.some(f=>f.path===focusItem.path)?focusItem:list[list.length-1]||null
        if(current&&next&&next.key===current.key&&next.version===current.version&&
           next.stamp===current.stamp&&next.size===current.size&&poolActive===isPool&&editing<0){
            chosen=list
            if(edit && isPool)syncSources([next])
            return
        }
        detailsScroll.contentY=0
        poolActive=isPool
        current=next
        chosen=list
        if (edit && current && editing<0) {
            lastEdited=current.key
            syncSources([current],false)
        }
        inspectCurrent()
        baseName.text=""
    }
    property string returnFile:""
    property string openingFolder:""
    function choosePage(toEdit) {
        edit=toEdit
        bridge.put("layout/editPage",toEdit)
    }
    function showMedia() {
        choosePage(false)
        if(returnFile && !openingFolder){
            const f=files.find(item=>item.key===returnFile)
            select(f?[f]:[],false)
            returnFile=""
        }
        active.forceActiveFocus()
        Qt.callLater(()=>app.active.reveal())
    }
    function enter() {
        if (!current) return
        if (current.dir) {bridge.browse(current.path);return}
        if (!poolActive) {returnFile=current.key;bridge.add([current.path],false,true);return}
        choosePage(true)
        select([current],true,current)
        media.forceActiveFocus()
        Qt.callLater(()=>media.reveal())
    }
    function showEdit() {
        if(edit)return
        if(current && !current.dir) {enter();return}
        const f=pool.find(item=>item.key===lastEdited) || media.rows[0]
        choosePage(true)
        select(f?[f]:[],true)
        media.forceActiveFocus()
    }
    function removeSelected() {
        if(bridge.busy||app.inputPending||editing>=0)return
        if (!poolActive) {
            if (images.length && !bridge.busy) confirm.show(images)
            return
        }
        const index=media.rows.findIndex(f=>f.key===current?.key)
        const keep=pool.filter(f=>!chosen.some(a=>a.path===f.path))
        let d=Object.assign({},drafts)
        for(let f of chosen) delete d[f.key]
        bridge.releaseInputs(chosen.map(f=>f.path),!keep.length)
        drafts=d; pool=keep
        const next=media.rows[Math.min(index,keep.length-1)]
        select(next?[next]:[],true)
        Qt.callLater(()=>media.reveal())
    }
    function addSelection(recurse) { bridge.add(chosen.map(f=>f.path),recurse) }
    function step(n) {
        if(editing>=0)return
        const rows=active.rows.filter(f=>!f.dir)
        const i=rows.findIndex(f=>f.path===current?.path)
        if (rows[i+n]) {select([rows[i+n]],poolActive); active.reveal()}
    }
    function go(n) {
        if(history[historyIndex+n]) { historyIndex+=n; bridge.browse(history[historyIndex]) }
    }
    function paste(toPool) {
        if(app.inputPending)return
        let list=bridge.clipboard()
        if (toPool) bridge.add(list)
        else bridge.transfer(list,folder,pool.map(f=>f.path),false)
    }
    function copy(move) {
        if (move && (poolActive || bridge.firstProtectedFile(images.map(f=>f.path),pool.map(p=>p.path)))) {
            log(tr("Remove references first")); return
        }
        if (images.length) bridge.copy(images.map(f=>f.path),move)
    }
    Connections {
        target: bridge
        function onLoaded(path,rows) {
            const changed=path!==folder
            if (history[historyIndex]!==path) {
                history=history.slice(0,++historyIndex).concat([path])
            }
            folder=path; address.text=path; files=rows
            if(openingFolder){
                const expected=openingFolder
                openingFolder=""
                if(!edit && path===expected && returnFile && !app.preserveSelection){
                    const f=rows.find(item=>item.key===returnFile)
                    returnFile=""
                    select(f?[f]:[],false)
                    disk.forceActiveFocus()
                    Qt.callLater(()=>disk.reveal())
                    return
                }
            }
            if (changed) { disk.home(); if (!poolActive) select([],false) }
            else if (!poolActive && current) {
                const found=rows.filter(f=>chosen.some(c=>c.path===f.path))
                const focus=found.find(f=>f.path===current?.path)
                select(found,false,focus)
            }
        }
        function onAdded(rows,openInEditor,keepSelection) {
            if(openInEditor && (!rows.length || app.preserveSelection))returnFile=""
            if(rows.length) {
                let known=new Set(pool.map(f=>f.path.toLowerCase()))
                let extra=rows.filter(f=>{let p=f.path.toLowerCase();if(known.has(p))return false;known.add(p);return true})
                pool=pool.concat(extra)
                if(extra.length)app.log(app.tr("Batch queue: ")+pool.length+app.tr(" file(s), sequential processing"))
                if(keepSelection || app.preserveSelection)return
                const keys=new Set(rows.map(f=>f.path.toLowerCase()))
                select(pool.filter(f=>keys.has(f.path.toLowerCase())),true)
                media.forceActiveFocus()
                Qt.callLater(media.reveal)
                if(openInEditor) enter()
            }
        }
        function onInspected(path,fields) {
            if(current?.path!==path)return
            details=fields
            if(fields.error) {
                const errors=Object.assign({},inspectionErrors)
                errors[current.key]={stamp:current.stamp,size:current.size,preset:inputPreset(current),message:fields.error}
                inspectionErrors=errors
                log(path+"  "+fields.error)
            }
            else log(app.tr("Source inspected: ")+fields.width+"×"+fields.height+", "+fields.chroma+", "+fields.bitDepth+"-bit, CICP "+[fields.color.primaries,fields.color.transfer,fields.color.matrix].join("/"))
        }
        function onInterpreted(changes) {
            let values=Object.assign({},app.decode)
            for(const row of changes) {
                const f=row.file
                if(row.preset)values[f.key]={preset:row.preset,version:row.version,stamp:f.stamp,size:f.size}
                else delete values[f.key]
            }
            app.decode=values
            if(changes.some(row=>row.path===app.current?.path))app.inspectCurrent()
        }
        function onMeasured(ref,p,sdr,tiles) { refPeak=ref; measuredPeak=p; sourceSdr=sdr; photo.tiles=tiles; app.updatePreview() }
        function onFrameReady(geometry,ticket) {
            viewer.geometry=geometry; viewer.frameId=ticket
            Qt.callLater(viewer.clampPan)
        }
        function onScopeReady(ticket) {viewer.scopeId=ticket}
        function onPhotoSaved(path,error) {
            if(!app.single)return
            app.saveError=error
            app.savedPath=path
            if(path){app.didSave=true;savedNotice.restart()}
        }
        function onLogLine(line) { log(line) }
        function onRefreshFolder(path) { if (!app.single && path===folder) {refresh.requested=path;refresh.restart()} }
    }
    Timer {
        id: refresh; interval: 400
        property string requested
        onTriggered: {
            if (requested !== folder) return
            if (bridge.busy) restart()
            else bridge.browse(folder)
        }
    }
    Component.onCompleted: {
        app.restoreFormats()
        if(opening) {
            const f=opening.file
            revision=opening.revision
            decode=opening.decode
            pool=[f];poolActive=true;chosen=[f];current=f
            lastEdited=f.key;returnFile=f.key
            if(single)edit=true
            else choosePage(true)
            if(previewKey===opening.key){
                details=opening.details
                refPeak=opening.ref;measuredPeak=opening.peak;sourceSdr=opening.sdr
                magnifier.nativeScale=opening.scale
            } else inspectCurrent()
            if(single)app.forceActiveFocus()
            else {
                openingFolder=bridge.parentOf(f.path)
                bridge.browse(openingFolder)
                media.forceActiveFocus()
            }
        } else {
            bridge.browse(bridge.initial)
            const filesToOpen=bridge.arguments()
            if(filesToOpen.length)bridge.add(filesToOpen,false,filesToOpen.length===1)
            else if(!Qt.application.arguments.slice(1).some(a=>!a.startsWith("-")) && bridge.get("layout/editPage",false)) {
                edit=true;poolActive=true
                media.forceActiveFocus()
            }
        }
        photo.parent=canvas
        photo.scale=Qt.binding(()=>viewer.zoom)
        photo.fp32=Qt.binding(()=>app.workingFloat)
        photo.serial=Qt.binding(()=>viewer.frameId)
        photo.bypass=Qt.binding(()=>hit.comparing||output.idx===8)
        photo.frame=Qt.binding(()=>app.draft.frame&&!photo.bypass?viewer.geometry:null)
        photo.mapping=Qt.binding(()=>photo.bypass?Qt.vector4d(0,0,0,0):app.mapping)
        photo.key=Qt.binding(()=>app.previewKey)
        opening=null
        updatePreview()
    }
    component T: Text {
        font.family: app.typeface(text); font.pixelSize:14
        color: app.ink; textFormat: Text.PlainText
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    component Btn: Button {
        id: b
        Keys.onPressed:e=>app.buttonKey(b,e)
        property bool active: false
        property bool primary: false
        property bool joinLeft:false
        property bool joinRight:false
        padding: 8; horizontalPadding: 7; verticalPadding: 4
        implicitHeight: 30; implicitWidth: Math.max(30,contentItem.implicitWidth+20)
        opacity: enabled ? 1 : 0.42
        contentItem: T { text:b.text; font.pixelSize:b.text.length>13?13:14; fontSizeMode:Text.HorizontalFit; minimumPixelSize:11; horizontalAlignment:Text.AlignHCenter; color:b.primary ? app.base : b.active ? app.blue : app.ink; font.bold:b.primary }
        background: Rectangle {
            radius:4; color:b.down?app.selected:b.primary?app.blue:b.hovered?app.hover:b.active?app.selected:app.panel
            topLeftRadius:b.joinLeft?0:radius;bottomLeftRadius:topLeftRadius
            topRightRadius:b.joinRight?0:radius;bottomRightRadius:topRightRadius
            border.width:b.visualFocus||(b.activeFocus&&app.dialogOpen)?2:1
            border.color:b.activeFocus ? (b.primary?app.ink:app.blue) : b.primary||b.active?color:app.line
        }
    }
    component Tool:Btn {
        id:tool
        required property string kind
        padding:0;horizontalPadding:0;verticalPadding:0
        implicitWidth:28;implicitHeight:28
        Layout.preferredWidth:28;Layout.preferredHeight:28
        ToolTip.visible:hovered&&!!text;ToolTip.delay:600;ToolTip.text:text
        contentItem:Glyph {icon:tool.kind;pen:tool.active?app.blue:app.ink}
    }
    component MediaTool:Tool {
        Layout.preferredWidth:30;Layout.preferredHeight:30
    }
    component PlaceRow:Rectangle {
        id:place
        required property string label
        required property string path
        property int depth:0
        property bool branch:false
        property bool expanded:false
        property bool drive:false
        property bool inTree:false
        signal expand()
        implicitHeight:26;implicitWidth:1;clip:true
        color:app.folder.toLowerCase()===path.toLowerCase()?app.selected:placeHover.hovered?app.hover:"transparent"
        radius:3
        HoverHandler {id:placeHover}
        MouseArea {
            anchors.fill:parent
            onClicked:e=>{
                if(place.branch&&e.x<mark.x+mark.width)place.expand()
                else bridge.browse(place.path)
            }
            onDoubleClicked:if(place.branch)place.expand()
        }
        T {
            id:mark;x:Math.min(parent.width*.46,(place.depth+(place.inTree?1:0))*13);width:20;height:parent.height
            visible:place.branch
            Item {
                anchors.centerIn:parent;width:7;height:7;rotation:place.expanded?45:-45
                Rectangle {anchors.right:parent.right;width:1.5;height:parent.height;color:app.ink}
                Rectangle {anchors.bottom:parent.bottom;height:1.5;width:parent.width;color:app.ink}
            }
        }
        Item {
            id:symbol;anchors.left:mark.right;width:16;height:parent.height
            DriveIcon {visible:place.drive;width:16;anchors.centerIn:parent}
            Rectangle {
                visible:!place.drive;anchors.centerIn:parent;width:15;height:10;color:place.path==="computer:"?app.blue:app.shade("f1c16c");radius:1
                Rectangle {visible:place.path!=="computer:";width:7;height:3;y:-2;radius:1;color:parent.color}
                Rectangle {visible:place.path==="computer:";width:8;height:1;y:12;x:3;color:parent.color}
            }
        }
        T {
            anchors.left:symbol.right;anchors.leftMargin:6;anchors.right:parent.right;anchors.rightMargin:3
            height:parent.height;text:place.label;font.pixelSize:13
            ToolTip.visible:truncated&&placeHover.hovered;ToolTip.delay:600;ToolTip.text:place.label
        }
    }
    component DriveIcon:Item {
        height:width*.6
        Rectangle {width:parent.width*.84;height:parent.height*.78;anchors.horizontalCenter:parent.horizontalCenter;color:app.muted;radius:width*.08}
        Rectangle {
            anchors.bottom:parent.bottom;width:parent.width;height:parent.height*.59;radius:width*.08
            color:app.line;border.color:app.ink
            Rectangle {x:parent.width*.14;anchors.verticalCenter:parent.verticalCenter;width:Math.max(2,parent.width*.08);height:width;radius:width/2;color:app.shade("70d692")}
        }
    }
    component Field: TextField {
        color:app.ink; font.family:app.typeface(text||placeholderText); font.pixelSize:14; padding:6
        implicitHeight:30; placeholderTextColor:app.muted; selectByMouse:true
        background:Rectangle {color:app.base;radius:4;border.color:parent.activeFocus?app.blue:app.line}
    }
    component NameField:Field {
        property string original
        onActiveFocusChanged:if(activeFocus)original=text
        function finish(){(app.editing>=0?app:app.active).forceActiveFocus()}
        onAccepted:finish()
        Keys.onEscapePressed:{text=original;finish()}
    }
    component Choice: PhotoChoice {
        id:choice
        theme:app
        Connections {
            target:choice.popup
            function onVisibleChanged(){
                if(choice.popup.visible)app.openChoice=choice
                else if(app.openChoice===choice)app.openChoice=null
            }
        }
    }
    component Check: CheckBox {
        id: ck
        // Mixed selections change the indicator only. Clicks still toggle the focused value.
        property bool mixed:false
        implicitHeight:25;padding:0;spacing:6
        opacity:enabled?1:0.45
        indicator:Rectangle {
            y:(ck.height-height)/2;radius:3;width:15;height:15;color:ck.checked||ck.mixed?app.blue:app.base;border.color:ck.checked||ck.mixed?app.blue:app.muted
            T {text:ck.mixed?"−":ck.checked?"✓":"";color:app.base;anchors.centerIn:parent;font.pixelSize:12}
        }
        contentItem:T {text:ck.text;leftPadding:21;font.pixelSize:13;fontSizeMode:Text.HorizontalFit; minimumPixelSize:11}
    }
    component Line: Rectangle { color:app.line; height:1; Layout.fillWidth:true }
    component Title: T { font.bold:true;font.pixelSize:14 }
    component Card: Rectangle { color:app.panel; radius:4;clip:true }
    component Divider:Item {
        id:bar
        required property string name
        required property real defaultSize
        required property int minimum
        required property int maximum
        property bool horizontal:false
        property bool leading:false
        property bool folded:false
        property int thickness:4
        property int preference:bridge.get("layout/"+name,0)
        readonly property int size:clamp(preference||defaultSize)
        signal expand()
        function clamp(n){return Math.max(minimum,Math.min(maximum,Math.round(n)))}
        function save(){if(!app.single)bridge.put("layout/"+name,preference)}
        function reset(){preference=0;save()}
        implicitWidth:horizontal?0:thickness
        implicitHeight:horizontal?thickness:0
        Layout.fillWidth:horizontal
        Layout.fillHeight:!horizontal
        z:2
        Rectangle {
            anchors.centerIn:parent
            width:bar.horizontal?bar.width:grip.highlighted?2:bar.thickness
            height:bar.horizontal?(grip.highlighted?2:bar.thickness):bar.height
            color:grip.highlighted?app.blue:bar.thickness===1?app.line:app.color
        }
        MouseArea {
            id:grip
            anchors.centerIn:parent
            width:bar.horizontal?bar.width:9
            height:bar.horizontal?9:bar.height
            cursorShape:bar.horizontal?Qt.SplitVCursor:Qt.SplitHCursor
            hoverEnabled:true;preventStealing:true
            readonly property bool highlighted:pressed||containsMouse
            property real origin
            property int initial
            property bool changed
            function position(e){
                const p=mapToItem(app,e.x,e.y)
                return bar.horizontal?p.y:p.x
            }
            onPressed:e=>{
                origin=position(e)
                initial=bar.folded?32:bar.size
                changed=false
            }
            function moveTo(e){
                const delta=(position(e)-origin)*(bar.leading?1:-1)
                if(!changed&&Math.abs(delta)<2)return
                if(bar.folded){
                    if(delta<=0)return
                    bar.expand()
                }
                changed=true
                bar.preference=bar.clamp(initial+delta)
            }
            onPositionChanged:e=>{if(pressed)moveTo(e)}
            onReleased:e=>{moveTo(e);if(changed)bar.save()}
            onDoubleClicked:bar.reset()
        }
    }
    component Slide: Slider {
        id:s;implicitHeight:26;implicitWidth:48;padding:5
        property int axis:4
        signal adjusted(real next)
        function advance(key,shift){
            const next=bridge.advance(axis,value,key,shift)
            if(axis<4)adjusted(next)
            else value=next
        }
        WheelHandler {
            target:null
            onWheel:e=>{
                if(e.angleDelta.y)s.advance(e.angleDelta.y>0?Qt.Key_Up:Qt.Key_Down,true)
                e.accepted=true
            }
        }
        snapMode:Slider.SnapAlways
        stepSize:axis===1||axis===2 ? .01:1
        Keys.onPressed:e=>{
            if([Qt.Key_Right,Qt.Key_Up,Qt.Key_Left,Qt.Key_Down,Qt.Key_Home,Qt.Key_End,Qt.Key_PageUp,Qt.Key_PageDown].includes(e.key)){
                advance(e.key,!!(e.modifiers&Qt.ShiftModifier));e.accepted=true
            }
        }
        background:Rectangle {
            x:s.leftPadding;y:s.height/2-1.5; width:s.availableWidth;height:3;color:app.line
            Rectangle {height:3;width:parent.width*s.visualPosition;color:app.blue}
        }
        handle:Rectangle {
            x:s.leftPadding+s.visualPosition*(s.availableWidth-width); y:(s.height-height)/2
            width:12;height:12;radius:6;color:s.pressed?app.blue:app.ink
        }
    }

    component Gallery: Item {
        id:g
        property bool inPool:false
        property int by:inPool?0:1
        property bool reverse:false
        property int zoom:148
        property int anchorIndex:-1
        property int caret:-1
        onRowsChanged:{caret=-1;anchorIndex=-1}
        onActiveFocusChanged:if(!activeFocus)caret=-1
        function navigate(i,mods){
            if(i<0||i>=rows.length)return
            if(anchorIndex<0)anchorIndex=app.poolActive===inPool?rows.findIndex(f=>f.key===app.current?.key):-1
            if((mods&Qt.ControlModifier)&&!(mods&Qt.ShiftModifier))caret=i
            else choose(i,mods)
            grid.positionViewAtIndex(i,GridView.Contain)
        }
        property bool list:false
        readonly property alias columnCount:mouse.columns
        readonly property alias tileWidth:grid.cellWidth
        readonly property alias tileHeight:grid.cellHeight
        readonly property alias boxing:mouse.boxing
        readonly property alias scrollOffset:mouse.offset
        readonly property var rows:bridge.sorted(inPool?app.pool:app.files,by,reverse)
        function home(){grid.positionViewAtBeginning();anchorIndex=-1}
        function reveal(){
            const i=rows.findIndex(f=>f.path===app.current?.path)
            if(i>=0) {
                grid.forceLayout()
                grid.positionViewAtIndex(i,GridView.Contain)
            }
        }
        function choose(i,mods) {
            let f=rows[i]
            if(!f)return
            caret=-1
            let a=app.poolActive===inPool?app.chosen.slice():[]
            if ((mods & Qt.ShiftModifier) && anchorIndex>=0 && anchorIndex<rows.length) {
                const range=rows.slice(Math.min(i,anchorIndex),Math.max(i,anchorIndex)+1)
                a=mods&Qt.ControlModifier?Array.from(new Map(a.concat(range).map(item=>[item.key,item])).values()):range
            } else {
                if(mods&Qt.ControlModifier) {
                    let k=a.findIndex(x=>x.path===f.path)
                    if(k<0)a.push(f);else a.splice(k,1)
                } else a=[f]
                anchorIndex=i
            }
            app.select(a,inPool,f)
        }
        function selectAllPhotos(){
            caret=-1
            if(app.editing>=0)return
            forceActiveFocus()
            const all=rows.filter(f=>!f.dir)
            if(all.length)app.select(all,inPool,app.poolActive===inPool?app.current:all[0])
        }
        function clearSelection() { caret=-1;anchorIndex=-1;app.select([],g.inPool) }
        function menu(point){
            g.forceActiveFocus()
            if(app.poolActive!==g.inPool)clearSelection()
            app.galleryMenu(g,point||g.mapToItem(app,g.width-240,0))
        }
        Keys.onPressed:e=>{
            if(!app.workspaceInput||app.editing>=0)return
            const mods=e.modifiers&~Qt.KeypadModifier
            const ctrl=mods===Qt.ControlModifier
            const plain=mods===Qt.NoModifier
            const selection=!(mods&~(Qt.ControlModifier|Qt.ShiftModifier))
            let i=caret>=0?caret:rows.findIndex(f=>f.path===app.current?.path)
            let cols=Math.max(1,Math.floor(grid.width/grid.cellWidth))
            e.accepted=true
            if(ctrl&&e.key===Qt.Key_A)selectAllPhotos()
            else if(plain&&e.key===Qt.Key_Escape){if(viewer.pin)viewer.pin=null;else clearSelection()}
            else if((plain&&e.key===Qt.Key_Menu)||(e.key===Qt.Key_F10&&mods===Qt.ShiftModifier))menu()
            else if(plain&&e.key===Qt.Key_Backspace&&inPool&&app.poolActive){if(!e.isAutoRepeat)app.removeSelected()}
            else if(selection&&[Qt.Key_Home,Qt.Key_End,Qt.Key_PageUp,Qt.Key_PageDown].includes(e.key)){
                let page=Math.max(1,Math.floor(grid.height/grid.cellHeight))*cols
                navigate(e.key===Qt.Key_Home?0:e.key===Qt.Key_End?rows.length-1:Math.max(0,Math.min(rows.length-1,i+(e.key===Qt.Key_PageUp?-page:page))),e.modifiers)
            }
            else if(ctrl&&e.key===Qt.Key_V) app.paste(inPool)
            else if(ctrl&&(e.key===Qt.Key_C||e.key===Qt.Key_X))app.copy(e.key===Qt.Key_X)
            else if(plain&&e.key===Qt.Key_Delete&&inPool===app.poolActive){if(!e.isAutoRepeat)app.removeSelected()}
            else if(plain&&e.key===Qt.Key_Backspace&&!inPool)bridge.browse(bridge.parentOf(app.folder))
            else if((plain||(ctrl&&!inPool))&&(e.key===Qt.Key_Return||e.key===Qt.Key_Enter)) {
                if(e.isAutoRepeat)return
                if(ctrl)app.addSelection(false);else app.enter()
            } else if(ctrl&&e.key===Qt.Key_Space&&!e.isAutoRepeat){
                choose(i,e.modifiers)
                caret=i
            } else if(plain&&e.key===Qt.Key_Space&&!e.isAutoRepeat&&app.current&&!app.current.dir) app.peek=true
            else {
                let delta=e.key===Qt.Key_Left?-1:e.key===Qt.Key_Right?1:e.key===Qt.Key_Up?-cols:e.key===Qt.Key_Down?cols:0
                if(selection&&delta)navigate(Math.max(0,Math.min(rows.length-1,i+delta)),e.modifiers)
                else e.accepted=false
            }
        }
        GridView {
            id:grid
            objectName:g.inPool?"mediaGrid":"folderGrid"
            acceptedButtons:Qt.NoButton
            boundsBehavior:Flickable.StopAtBounds
            anchors.fill:parent; anchors.rightMargin:7; clip:true
            model:g.rows
            cellWidth:Math.max(1,Math.floor(width/Math.max(1,g.list?1:Math.round(width/g.zoom))))
            cellHeight:g.list?46:Math.round(cellWidth*0.72)+28
            onWidthChanged:if(g.inPool&&app.poolActive)Qt.callLater(g.reveal)
            cacheBuffer:80
            ScrollBar.vertical:ScrollBar { x:grid.width; width:7 }
            WheelHandler {
                acceptedModifiers:Qt.ControlModifier
                onWheel:e=>{g.zoom=Math.min(300,Math.max(92,g.zoom+(e.angleDelta.y>0?14:-14)));e.accepted=true}
            }
            delegate:Item {
                id:cell
                required property var modelData
                required property int index
                readonly property bool marked:mouse.boxing?mouse.selection.has(modelData.key):
                    app.poolActive===g.inPool&&app.chosen.some(f=>f.path===modelData.path)
                readonly property real labelWidth:Math.min(caption.width,caption.implicitWidth)
                width:grid.cellWidth; height:grid.cellHeight
                Rectangle {
                    id:tile
                    Rectangle {
                        anchors.fill:parent; anchors.margins:-2; radius:4
                        visible:g.activeFocus&&g.caret===cell.index
                        color:"transparent";border.color:app.ink
                    }
                    x:4;y:4;width:g.list?54:cell.width-8;height:g.list?38:cell.height-30
                    radius:3;color:app.base
                    border.width:cell.marked?2:mouse.hoverIndex===cell.index?1:0
                    border.color:cell.marked?app.blue:app.muted
                    HdrImage {
                        statusColor:app.imageStatusColor
                        anchors.fill:parent;anchors.margins:3
                        key:cell.modelData.dir?"":"thumb/"+app.imageId(cell.modelData)
                    }
                    Rectangle {
                        visible:cell.modelData.dir&&!cell.modelData.drive;anchors.centerIn:parent
                        width:Math.min(parent.width*0.54,68);height:width*0.64;color:app.shade("f1c16c");radius:3
                        Rectangle {width:parent.width*0.43;height:parent.height*0.25;y:-height/2;radius:3;color:parent.color}
                    }
                    DriveIcon {visible:!!cell.modelData.drive;anchors.centerIn:parent;width:Math.min(parent.width*.62,68)}
                    Rectangle {
                        visible:g.inPool && app.adjusted(app.drafts[cell.modelData.key])
                        anchors.left:parent.left;anchors.top:parent.top;anchors.margins:4
                        width:21;height:18;color:app.selected;radius:2
                        T {anchors.centerIn:parent;text:"±";font.bold:true}
                    }
                }
                T {
                    id:caption
                    x:g.list?67:5; y:g.list?0:tile.height+4
                    width:cell.width-x-5;height:g.list?cell.height:23
                    text:cell.modelData.name; horizontalAlignment:g.list?Text.AlignLeft:Text.AlignHCenter
                    elide:Text.ElideMiddle; font.pixelSize:13
                    color:cell.marked?app.blue:app.ink
                }
            }
        }
        MouseArea {
            id:mouse
            anchors.fill:grid
            acceptedButtons:Qt.LeftButton|Qt.RightButton
            hoverEnabled:true;preventStealing:true
            property point origin
            property point press
            property int startIndex:-1
            property int modifiers:0
            property bool pending:false
            property bool boxing:false
            property var initial:[]
            property var selection:new Map()
            readonly property int columns:Math.max(1,Math.floor(grid.width/grid.cellWidth))
            readonly property real offset:grid.contentY-grid.originY
            readonly property int hoverIndex:containsMouse?hitIndex(mouseX,mouseY):-1
            readonly property real boxLeft:Math.min(origin.x,mouseX)
            readonly property real boxTop:Math.min(origin.y,mouseY+offset)
            readonly property real boxRight:Math.max(origin.x,mouseX)
            readonly property real boxBottom:Math.max(origin.y,mouseY+offset)
            function hitIndex(x,y){
                const i=grid.indexAt(x+grid.contentX,y+grid.contentY)
                if(i<0)return -1
                const item=grid.itemAtIndex(i)
                if(!item)return -1
                const dx=x+grid.contentX-item.x,dy=y+grid.contentY-item.y
                if(g.list)return dx>=4&&dx<=67+item.labelWidth+5&&dy>=4&&dy<grid.cellHeight-4?i:-1
                if(dy<4||dy>grid.cellHeight-4)return -1
                if(dy>=grid.cellHeight-26)return Math.abs(dx-grid.cellWidth/2)<=item.labelWidth/2+3?i:-1
                return dx>=4&&dx<grid.cellWidth-4?i:-1
            }
            function collect(){
                const cw=grid.cellWidth,ch=grid.cellHeight
                const first=Math.max(0,Math.floor(boxTop/ch))
                const end=Math.min(Math.ceil(g.rows.length/columns),Math.floor(boxBottom/ch)+1)
                const items=new Map(initial.map(f=>[f.key,f]))
                for(let row=first;row<end;++row){
                    if(boxTop>=(row+1)*ch-4||boxBottom<row*ch+4)continue
                    for(let col=0;col<columns;++col){
                        if(boxLeft>=(col+1)*cw-4||boxRight<col*cw+4)continue
                        const f=g.rows[row*columns+col]
                        if(!f)break
                        if((modifiers&Qt.ControlModifier)&&items.has(f.key))items.delete(f.key)
                        else items.set(f.key,f)
                    }
                }
                selection=items
            }
            function finish(){
                boxing=false;pending=false;startIndex=-1
                app.dragging=false;initial=[];selection=new Map()
            }
            onPressed:e=>{
                g.forceActiveFocus()
                g.caret=-1
                press=Qt.point(e.x,e.y);origin=Qt.point(e.x,e.y+offset)
                modifiers=e.modifiers
                startIndex=hitIndex(e.x,e.y)
                const extend=modifiers&(Qt.ShiftModifier|Qt.ControlModifier)
                initial=extend&&app.poolActive===g.inPool?app.chosen.slice():[]
                if(startIndex<0){
                    if(!extend||e.button===Qt.RightButton)g.clearSelection()
                    return
                }
                const f=g.rows[startIndex]
                pending=!extend&&app.poolActive===g.inPool&&app.chosen.some(row=>row.key===f.key)
                if(e.button===Qt.RightButton){
                    app.select(pending?app.chosen:[f],g.inPool,f)
                    pending=false
                }else if(!pending)g.choose(startIndex,modifiers)
            }
            onPositionChanged:e=>{
                if(!(pressedButtons&Qt.LeftButton))return
                if(!boxing&&!app.dragging&&Math.hypot(e.x-press.x,e.y-press.y)<5)return
                pending=false
                if(!g.inPool&&startIndex>=0){
                    app.dragPoint=mapToItem(app,e.x,e.y)
                    app.dragging=true
                }else{
                    boxing=true
                    collect()
                }
            }
            onReleased:e=>{
                if(e.button===Qt.RightButton)g.menu(mapToItem(app,e.x,e.y))
                else if(boxing){
                    collect()
                    const chosen=Array.from(selection.values())
                    g.anchorIndex=g.rows.findIndex(f=>f.key===chosen[0]?.key)
                    app.select(chosen,g.inPool)
                }else if(app.dragging){
                    if(media.contains(mapToItem(media,e.x,e.y)))app.addSelection(false)
                }else if(pending)g.choose(startIndex,0)
                finish()
            }
            onCanceled:finish()
            onDoubleClicked:e=>{if(e.button===Qt.LeftButton&&hitIndex(e.x,e.y)>=0)app.enter()}
            Timer {
                interval:16;repeat:true
                running:mouse.boxing&&(mouse.mouseY<18||mouse.mouseY>mouse.height-18)
                onTriggered:{
                    const step=mouse.mouseY<18?-1:1
                    const y=Math.max(0,Math.min(grid.contentHeight-grid.height,mouse.offset+step*12))
                    if(y!==mouse.offset){grid.contentY=grid.originY+y;mouse.collect()}
                }
            }
        }
        Item {
            anchors.fill:grid;clip:true;visible:mouse.boxing
            Rectangle {
                x:mouse.boxLeft;y:mouse.boxTop-mouse.offset
                width:mouse.boxRight-mouse.boxLeft;height:mouse.boxBottom-mouse.boxTop
                color:Qt.alpha(app.blue,0.18);border.color:app.blue
            }
        }
        T {
            visible:!g.rows.length;anchors.centerIn:parent;color:app.muted
            text:g.inPool?app.tr("Drop images here or add files"):app.tr("No images")
        }
        Rectangle { anchors.fill:parent; visible:g.inPool&&app.dragging;color:"transparent";border.color:app.blue;border.width:2 }
    }
    property point dragPoint
    property bool dragging:false
    Shortcut {
        sequence:StandardKey.SelectAll
        enabled:app.editing<0&&app.workspaceInput&&!tasks.activeFocus&&
            !app.textFocus&&!app.openChoice
        onActivated:app.active.selectAllPhotos()
    }
    Rectangle {
        z:10;visible:dragging;color:selected;width:145;height:32;radius:4;x:dragPoint.x+8;y:dragPoint.y+8
        T {anchors.centerIn:parent;text:"＋  "+app.chosen.length+"   "+app.tr("Media pool")}
    }
    DropArea {
        enabled:app.workspaceInput&&app.editing<0&&!app.inputPending
        anchors.fill:parent
        onDropped:d=>{
            if(!d.hasUrls)return
            const paths=d.urls.map(u=>bridge.local(u)).filter(path=>path.length>0)
            if(paths.length)bridge.add(paths)
        }
    }
    function galleryMenu(g,pt) {
        const disk=!g.inPool, has=!!current, photos=images.length>0
        const selected=chosen.slice(), path=current?.path||folder
        const list=[]
        function add(label,fn,enabled=true,hotkey=""){ list.push({label,fn,enabled,hotkey}) }
        if(has) {
            function addInterpret(){add(tr("Interpret Image…"),()=>interpret.open(),!bridge.busy&&!app.inputPending)}
            if(!disk&&photos)addInterpret()
            if(disk&&!atComputer) {
                add(tr("Add to Media Pool"),()=>addSelection(false),true,"Ctrl+Enter")
                if(selected.some(f=>f.dir))add(tr("Add including subfolders"),()=>addSelection(true))
            }
            add(current.dir?tr("Open"):tr("Edit"),()=>app.enter(),true,"Enter")
            if(photos) {
                add(tr("Preview"),()=>app.peek=true,!current.dir,"Space")
                if(disk)addInterpret()
                add(tr("Open file"),()=>bridge.open(path),!current.dir)
                add(tr("Open containing folder"),()=>bridge.reveal(path))
                add(tr("Copy"),()=>app.copy(false),true,"Ctrl+C")
                if(disk)add(tr("Cut"),()=>app.copy(true),!bridge.busy,"Ctrl+X")
                add(disk?tr("Move originals to Recycle Bin…"):tr("Remove from pool"),()=>app.removeSelected(),!app.inputPending&&!bridge.busy,"Del")
            }
        } else if(disk&&!atComputer)add(tr("Show in Explorer"),()=>bridge.open(folder))
        if(!disk)add(tr("Add files"),()=>picker.open(),true,"Ctrl+I")
        add(disk?tr("Paste into folder"):tr("Add from clipboard"),()=>app.paste(g.inPool),!app.inputPending&&bridge.clipboard().length>0&&(!disk||(!bridge.busy&&!atComputer)),"Ctrl+V")
        add(tr("Select all"),()=>g.selectAllPhotos(),g.rows.length>0,"Ctrl+A")
        if(!disk)add(tr("Clear"),()=>confirm.show([]),!!pool.length&&!bridge.busy&&!app.inputPending&&editing<0)
        list.push({})
        add(tr("Thumbnails"),()=>g.list=false,true,g.list?"":"✓")
        add(tr("List"),()=>g.list=true,true,g.list?"✓":"")
        add(tr("Larger thumbnails"),()=>{g.list=false;g.zoom=Math.min(300,g.zoom+24)},g.zoom<300)
        add(tr("Smaller thumbnails"),()=>{g.list=false;g.zoom=Math.max(92,g.zoom-24)},g.zoom>92)
        list.push({})
        const labels=[tr("Order added"),tr("Name"),tr("Date modified"),tr("Size")]
        for(let i=disk?1:0;i<4;++i)add(labels[i],()=>{g.by=i;g.anchorIndex=-1;Qt.callLater(g.reveal)},true,g.by===i?"✓":"")
        add(tr("Descending"),()=>{g.reverse=!g.reverse;Qt.callLater(g.reveal)},true,g.reverse?"✓":"")
        add(tr("Refresh"),()=>app.refreshFiles(),true,"F5")
        context.show(pt,list)
    }
    function clearPool(){ if(editing>=0||bridge.busy||app.inputPending)return; bridge.releaseInputs([],true);pool=[];drafts={};inspectionErrors={};select([],true) }
    function refreshFiles(){
        if(editing>=0)return
        bridge.browse(folder)
        syncSources(pool.concat(files.filter(f=>decode[f.key]||drafts[f.key])),false)
        ++revision
        inspectionErrors={}
        if(current&&!current.dir)inspectCurrent()
    }
    Popup {
        id:context;objectName:"contextMenu"
        parent:Overlay.overlay
        popupType:Popup.Item
        margins:6
        property var entries:[]
        property point origin
        readonly property real maxW:Math.min(app.width,app.Overlay.overlay?.width||app.width)
        readonly property real maxH:Math.min(app.height,app.Overlay.overlay?.height||app.height)
        x:Math.max(6,Math.min(origin.x,maxW-width-6))
        y:Math.max(6,Math.min(origin.y,maxH-height-6))
        focus:true;modal:true;dim:false;padding:4
        readonly property int rowHeight:24
        readonly property int gap:8
        width:Math.min(maxW-12,bridge.language===5?252:bridge.language===0?300:344)
        height:Math.min(maxH-12,entries.reduce((n,e)=>n+(e.label?rowHeight:gap),8))
        closePolicy:Popup.CloseOnEscape|Popup.CloseOnPressOutside
        function show(pt,list){
            entries=list
            origin=app.mapToItem(parent,pt.x,pt.y)
            choices.currentIndex=-1
            open()
            choices.positionViewAtBeginning()
            choices.forceActiveFocus()
        }
        function run(entry){if(entry?.enabled){close();entry.fn()}}
        function step(direction){
            let i=choices.currentIndex<0&&direction<0?0:choices.currentIndex
            for(let n=0;n<entries.length;++n){
                i=(i+direction+entries.length)%entries.length
                if(entries[i].enabled){choices.currentIndex=i;choices.positionViewAtIndex(i,ListView.Contain);return}
            }
        }
        background:Rectangle{color:app.panel;radius:5;border.color:app.line}
        contentItem:ListView {
            id:choices;clip:true;model:context.entries
            ScrollBar.vertical:ScrollBar{}
            Keys.onPressed:e=>{
                if(![Qt.Key_Up,Qt.Key_Down,Qt.Key_Return,Qt.Key_Enter].includes(e.key))return
                e.accepted=true
                if(e.modifiers&~Qt.KeypadModifier)return
                if(e.key===Qt.Key_Up||e.key===Qt.Key_Down)context.step(e.key===Qt.Key_Up?-1:1)
                else if(!e.isAutoRepeat)context.run(context.entries[currentIndex])
            }
            delegate:ItemDelegate {
                id:choice
                required property var modelData
                required property int index
                width:choices.width;height:modelData.label?context.rowHeight:context.gap
                topPadding:0;bottomPadding:0
                enabled:!!modelData.enabled
                hoverEnabled:true;leftPadding:10;rightPadding:11
                onClicked:context.run(modelData)
                onHoveredChanged:if(hovered&&context.opened)choices.currentIndex=index
                background:Rectangle{color:choice.enabled&&choices.currentIndex===choice.index?app.selected:app.panel
                    Rectangle{visible:!choice.modelData.label;anchors.centerIn:parent;height:1;width:parent.width-12;color:app.line}
                }
                contentItem:RowLayout{
                    spacing:12
                    T{Layout.fillWidth:true;Layout.preferredWidth:1;font.pixelSize:13; text:choice.modelData.label||"";color:choice.enabled?app.ink:app.muted}
                    T{text:choice.modelData.hotkey||"";color:app.muted;font.pixelSize:12}
                }
            }
        }
    }
    FileDialog {
        id:picker;fileMode:FileDialog.OpenFiles
        nameFilters:app.imageFilters
        onAccepted:bridge.add(selectedFiles.map(url=>bridge.local(url)))
    }
    Timer {id:savedNotice;interval:3500;onTriggered:app.savedPath=""}
    function saveTo(path) {
        if(!single||!path||bridge.busy||!current)return
        savedPath=""
        saveError=bridge.savePhoto(current.path,current.version,inputPreset(current),output.config(),draft,
                                   path,details.gainMapDefaultExportExtension||"")
    }
    FileDialog {
        id:saveDialog;objectName:"singleSaveDialog"
        fileMode:FileDialog.SaveFile
        function prepare(){
            const f=app.current
            const ext=bridge.saveExtension(f.path,output.config(),app.details.gainMapDefaultExportExtension||"")
            const dir=f.path.slice(0,f.path.lastIndexOf("/")+1)
            const stem=f.name.slice(0,f.name.lastIndexOf("."))
            defaultSuffix=ext.slice(1)
            nameFilters=[ext.slice(1).toUpperCase()+" (*"+ext+")"]
            currentFolder=bridge.localUrl(dir)
            selectedFile=bridge.localUrl(dir+stem+output.autoSuffix+ext)
        }
        onAccepted:app.saveTo(bridge.local(selectedFile))
    }
    Shortcut {sequence:"Alt+Left";enabled:app.single&&!app.peek&&!app.dialogOpen;autoRepeat:false;onActivated:app.returnToViewer()}
    Shortcut {sequence:"Ctrl+Shift+S";enabled:saveButton.visible&&saveButton.enabled&&!app.dialogOpen;autoRepeat:false;onActivated:saveButton.click()}
    FolderDialog {
        id:destination
        onAccepted:app.outFolder=bridge.local(selectedFolder)
    }
    Shortcut {sequence:"Ctrl+I";enabled:app.workspaceInput&&app.editing<0;onActivated:picker.open()}
    Shortcut {sequence:"Ctrl+L";enabled:app.workspaceInput&&!app.edit;onActivated:{address.forceActiveFocus();address.selectAll()}}
    Shortcut {sequence:"F5";enabled:app.workspaceInput;onActivated:app.refreshFiles()}
    readonly property bool textFocus:{
        const item=app.Window.window?.activeFocusItem
        return item instanceof TextInput || item instanceof TextEdit || (item instanceof ComboBox && item.editable)
    }
    Shortcut {sequence:"F11";enabled:!app.dialogOpen&&(app.peek||!!app.current&&!app.current.dir);autoRepeat:false;onActivated:app.peek=!app.peek}
    Shortcut {sequence:"Escape";enabled:!app.dialogOpen&&!app.textFocus&&!app.openChoice&&(app.peek||!!viewer.pin||app.single);autoRepeat:false;onActivated:if(app.peek)app.peek=false;else if(viewer.pin)viewer.pin=null;else app.returnToViewer()}
    Shortcut {sequence:"Space";enabled:!app.dialogOpen&&app.peek&&!app.textFocus&&!app.openChoice;autoRepeat:false;onActivated:app.peek=false}
    Shortcut {sequence:"Left";enabled:!app.dialogOpen&&app.peek&&!app.textFocus&&!app.openChoice;onActivated:app.step(-1)}
    Shortcut {sequence:"Right";enabled:!app.dialogOpen&&app.peek&&!app.textFocus&&!app.openChoice;onActivated:app.step(1)}
    onPeekChanged:{
        if(peek)app.forceActiveFocus()
        bridge.setPreviewFullscreen(peek)
        if(!peek)(single?app:active).forceActiveFocus()
        if(!peek&&viewer.scopeMode)app.updatePreview()
    }

    property string outFolder:""
    property string lastFolder:""
    property bool collapsed:bridge.get("layout/activityCollapsed",true)
    onCollapsedChanged:if(!single)bridge.put("layout/activityCollapsed",collapsed)
    function resetPanels(){
        for(const bar of [navigationDivider,poolDivider,editDivider,adjustDivider,exportDivider,tasksDivider,activityDivider])
            bar.reset()
        collapsed=true
        viewer.controls=true
        viewer.leftFolded=viewer.rightFolded=false
    }
    function restoreFormats(){
        formats=JSON.parse(bridge.get("formats","{}"))
        const idx=Number(bridge.get("format",0))
        output.load(formats[idx]||{idx})
        outFolder=bridge.get("outFolder","")
        overwrite.currentIndex=bridge.get("overwrite",0)
    }
    function hasFrameEdits() {
        return Object.values(drafts).some(d=>d.frame || d.caption || d.params)
    }
    function resetExportOptions() {
        formats={}
        output.load({idx:0})
        browserFrame=false
        const remaining={}
        for(const key of Object.keys(drafts)) {
            const d=drafts[key]
            if(adjusted(d))remaining[key]=Object.assign(lightValues(d),{sourceVersion:d.sourceVersion})
        }
        drafts=remaining
        saveFormats()
    }
    function saveFormats(){
        if(single||editing>=0)return
        formats[output.idx]=output.config()
        bridge.put("formats",JSON.stringify(formats))
        bridge.put("format",output.idx)
        bridge.put("outFolder",outFolder)
        bridge.put("overwrite",overwrite.currentIndex)
    }
    function enqueue(now) {
        if(bridge.busy||app.inputPending||!images.length||allFailed)return
        const first=app.jobs.length
        if(editing>=0) {
            if(bridge.enqueue(taskPath,inputPreset(current),output.config(),taskDraft,editing))finishEdit()
            return
        }
        saveFormats()
        const cfg=output.config()
        const versions=syncSources(images.filter(f=>drafts[f.key]||decode[f.key]))
        bridge.enqueueBatch(images.map(f=>{
            const stored=poolActive?drafts[f.key]:null
            const version=versions.get(f.key)
            const draft=poolActive?photoDraft(stored&&stored.sourceVersion===version?stored:null):browserDraft
            const preset=decode[f.key]?.version===version?inputPreset(f):0
            return {path:f.path,preset,draft,error:inspectionError(f)}
        }),cfg)
        if(now)bridge.start(first,false)
    }
    function editTask(i) {
        if(bridge.busy||app.inputPending||editing>=0)return
        const data=bridge.recipe(i)
        if(!data.file)return
        saved={cfg:output.config(),selection:chosen,focus:current,pool:poolActive,edit,formats,lastFolder}
        lastFolder=""
        formats={}
        taskDraft=data.draft;taskPath=data.file.path;editing=i
        edit=true
        select([data.file],true)
        output.load(data.cfg)
        baseName.text=data.cfg.base
        outFolder=data.cfg.folder
        overwrite.currentIndex=data.cfg.overwrite?1:0
    }
    function finishEdit(){
        const backup=saved
        if(!backup)return
        saved=null;editing=-1;taskPath=""
        current=null
        formats=backup.formats;lastFolder=backup.lastFolder
        edit=backup.edit
        select(backup.selection,backup.pool,backup.focus)
        output.load(backup.cfg)
        baseName.text=backup.cfg.base;outFolder=backup.cfg.folder
        overwrite.currentIndex=backup.cfg.overwrite?1:0
        Qt.callLater(()=>app.active.reveal())
    }
    function taskMenu(i,pt){
        tasks.currentIndex=i
        tasks.forceActiveFocus()
        const j=jobs[i], idle=!app.inputPending&&!bridge.busy&&editing<0
        const list=[]
        function add(label,fn,enabled=true,hotkey=""){list.push({label,fn,enabled,hotkey})}
        if(j){
            const converted=j.state==="done"&&bridge.exists(j.output)
            add(tr("Start task"),()=>bridge.start(i,true),idle)
            add(tr("Edit settings"),()=>app.editTask(i),idle,"F2")
            add(tr("Clear task status"),()=>bridge.resetStatus(i),idle)
            add(tr("Delete task"),()=>tasks.removeJob(i),tasks.canRemove(i),"Del")
            list.push({})
            add(tr("Open source file"),()=>bridge.open(j.path))
            add(tr("Open source folder"),()=>bridge.reveal(j.path))
            add(tr("Open converted file"),()=>bridge.open(j.output),converted,"Enter")
            add(tr("Open converted folder"),()=>bridge.reveal(j.output),converted)
            list.push({})
        }
        add(tr("Remove completed"),()=>tasks.removeFinished(),tasks.canRemoveFinished)
        add(tr("Remove all"),()=>tasks.removeAll(),tasks.canRemoveAll)
        context.show(pt,list)
    }
    ColumnLayout {
        anchors.fill:parent;spacing:0;visible:!app.peek
        Rectangle {
            visible:!app.single
            Layout.fillWidth:true;implicitHeight:46;color:app.base
            Row {
                anchors.left:parent.left;anchors.leftMargin:14;anchors.verticalCenter:parent.verticalCenter;spacing:10
                Title {
                    objectName:"settingsButton";text:"HDR Bridge";font.pixelSize:19;height:30;color:brandHover.hovered?app.blue:app.ink
                    HoverHandler{id:brandHover;cursorShape:Qt.PointingHandCursor}
                    TapHandler{onTapped:settings.open()}
                    ToolTip.visible:brandHover.hovered;ToolTip.delay:600;ToolTip.text:app.tr("Settings")
                }
                T {
                    text:Qt.application.version+(bridge.updates.active?"  …":bridge.updates.version?app.tr(" • update available"):"")
                    color:versionHover.hovered||bridge.updates.version?app.blue:app.muted;font.pixelSize:13;height:30
                    HoverHandler{id:versionHover;cursorShape:Qt.PointingHandCursor}
                    TapHandler{onTapped:bridge.updates.check(true)}
                    ToolTip.visible:versionHover.hovered;ToolTip.text:app.tr("Update check")
                }
            }
            Row {
                anchors.right:parent.right;anchors.rightMargin:12;anchors.verticalCenter:parent.verticalCenter;spacing:6
                Btn {
                    width:152
                    text:app.tr("Reset layout")
                    onClicked:{
                        app.resetPanels()
                    }
                }
                Btn {id:resetOutputButton;width:152;text:app.tr("Reset settings");enabled:app.editing<0&&!bridge.busy;onClicked:resetOutputs.open()}
            }
            Row {
                anchors.centerIn:parent;spacing:4
                Btn {enabled:app.editing<0;text:app.tr("Media");width:96;active:!app.edit;onClicked:app.showMedia()}
                Btn {text:app.tr("Edit");width:96;active:app.edit;onClicked:app.showEdit()}
            }
        }
        Rectangle {
            visible:app.single;Layout.fillWidth:true;implicitHeight:48;color:app.base
            RowLayout {
                anchors.fill:parent;anchors.leftMargin:12;anchors.rightMargin:12;spacing:12
                Btn {
                    objectName:"backToViewer"
                    text:"‹   "+app.tr("Back to viewer")
                    enabled:!bridge.busy&&!app.inputPending
                    onClicked:app.returnToViewer()
                }
                T {Layout.fillWidth:true;Layout.preferredWidth:1;horizontalAlignment:Text.AlignHCenter;text:app.current?.name||""}
                QuickSettings {id:quickSettings;host:app}
                Btn {
                    objectName:"openWorkspace";text:app.tr("Open in workspace")+"   →"
                    enabled:!bridge.busy&&!app.inputPending
                    onClicked:app.openWorkspace()
                }
            }
        }
        RowLayout {
            id:body
            Layout.fillWidth:true;Layout.fillHeight:true;Layout.topMargin:4;spacing:0
            // Keep room for the active canvas as the window narrows. Preferences
            // stay intact when a smaller screen temporarily limits a pane.
            readonly property int centerMin:app.edit?280:414
            readonly property int sideBudget:app.width-centerMin-(app.edit?12:8)
            Item {
                id:editPoolSlot;enabled:app.editing<0
                visible:!app.single&&app.edit&&!viewer.leftFolded
                Layout.fillHeight:true
                Layout.fillWidth:false
                Layout.preferredWidth:editDivider.size
            }
            Divider {
                id:editDivider;name:"editPool";visible:editPoolSlot.visible;leading:true
                defaultSize:Math.max(166,Math.min(300,app.width*.15))
                minimum:148;maximum:body.sideBudget-exportDivider.size-tasksDivider.size
            }
            ColumnLayout {
                id:centerPane
                Layout.fillWidth:true;Layout.minimumWidth:body.centerMin;Layout.fillHeight:true;spacing:0
                Card {
                    id:browser
                    Layout.fillWidth:true;Layout.fillHeight:true;visible:!app.edit
                    readonly property bool historyEnabled:visible&&!app.dragging&&app.workspaceInput&&
                        (folderHoverArea.hovered||disk.activeFocus||address.activeFocus)
                    HoverHandler {id:folderHoverArea}
                    TapHandler {
                        acceptedButtons:Qt.BackButton|Qt.ForwardButton
                        enabled:!app.dragging&&app.workspaceInput
                        onTapped:(point,button)=>app.go(button===Qt.BackButton?-1:1)
                    }
                    // Some mouse drivers send browser keys instead of side-button events.
                    Shortcut {sequences:["Back","Alt+Left"];enabled:browser.historyEnabled;autoRepeat:false;onActivated:app.go(-1)}
                    Shortcut {sequences:["Forward","Alt+Right"];enabled:browser.historyEnabled;autoRepeat:false;onActivated:app.go(1)}
                    RowLayout {
                        id:browserRow
                        anchors.fill:parent;anchors.margins:9;anchors.topMargin:6;anchors.bottomMargin:6;spacing:9
                        ColumnLayout {
                            id:placesColumn
                            visible:browserRow.width>=510
                            Layout.fillWidth:false
                            Layout.preferredWidth:navigationDivider.size
                            Layout.minimumWidth:navigationDivider.size
                            Layout.maximumWidth:navigationDivider.size
                            Layout.fillHeight:true
                            spacing:1
                            Title {text:app.tr("Folders");Layout.preferredHeight:29;leftPadding:6}
                            Repeater {
                                model:bridge.places
                                delegate:PlaceRow {
                                    required property string modelData
                                    Layout.fillWidth:true;path:modelData
                                    label:modelData.split("/").filter(x=>x).pop()||modelData
                                }
                            }
                            PlaceRow {
                                id:computerRow
                                Layout.fillWidth:true;branch:true;expanded:true
                                label:app.tr("This PC");path:"computer:"
                                onExpand:expanded=!expanded
                            }
                            TreeView {
                                id:directories
                                Layout.fillWidth:true;Layout.fillHeight:true;Layout.minimumHeight:0
                                model:computerRow.expanded?bridge.folderTree:null
                                columnWidthProvider:col=>col===0?width:0
                                rowSpacing:1;clip:true;boundsBehavior:Flickable.StopAtBounds
                                onWidthChanged:forceLayout()
                                ScrollBar.vertical:ScrollBar {}
                                delegate:PlaceRow {
                                    required property int row
                                    required property string fileName
                                    required property string filePath
                                    required property bool hasChildren
                                    inTree:true
                                    required depth
                                    required expanded
                                    drive:/^[a-z]:[\\/]?$/i.test(filePath)
                                    path:filePath.replace(/\\/g,"/")
                                    label:drive?path.slice(0,2)+"\\":fileName
                                    branch:hasChildren
                                    onExpand:directories.toggleExpanded(row)
                                }
                            }
                        }
                        Divider {
                            id:navigationDivider;name:"places";visible:placesColumn.visible;leading:true;thickness:1
                            defaultSize:Math.max(128,Math.min(168,browserRow.width*.16))
                            minimum:112;maximum:browserRow.width-360
                        }
                        ColumnLayout {
                            Layout.fillWidth:true;Layout.preferredWidth:1;Layout.fillHeight:true;spacing:7
                            RowLayout {
                                spacing:4
                                MediaTool {kind:"left";text:app.tr("Back");enabled:app.historyIndex>0;onClicked:app.go(-1)}
                                MediaTool {kind:"right";text:app.tr("Forward");enabled:app.historyIndex+1<app.history.length;onClicked:app.go(1)}
                                MediaTool {kind:"parent";text:app.tr("Up one level");enabled:!app.atComputer;onClicked:bridge.browse(bridge.parentOf(app.folder))}
                                Field {
                                    id:address;Layout.fillWidth:true;Layout.preferredWidth:120;Layout.minimumWidth:55;clip:true
                                    color:activeFocus?app.ink:"transparent"
                                    onAccepted:{bridge.browse(text);disk.forceActiveFocus()}
                                    onActiveFocusChanged:if(!activeFocus)text=app.folder
                                    Flickable {
                                        id:crumbs
                                        visible:!address.activeFocus;anchors.fill:parent;anchors.margins:2
                                        clip:true;contentWidth:parts.width;contentHeight:height
                                        boundsBehavior:Flickable.StopAtBounds
                                        onContentWidthChanged:contentX=Math.max(0,contentWidth-width)
                                        onWidthChanged:contentX=Math.max(0,contentWidth-width)
                                        T {
                                            x:crumbs.contentX+3;height:26;text:"…";color:app.muted
                                            visible:crumbs.contentX>0
                                        }
                                        Row {
                                            id:parts
                                            Repeater {
                                                model:[{name:app.tr("This PC"),path:"computer:"}].concat(bridge.breadcrumbs(app.folder))
                                                delegate:Row {
                                                    required property var modelData
                                                    required property int index
                                                    opacity:crumbs.contentX>0&&x<crumbs.contentX+18&&index+1<parts.children.length-1?0:1
                                                    enabled:opacity>0
                                                    T {visible:index>0;text:"›";height:26;width:9;color:app.muted}
                                                    Button {
                                                        id:crumb;height:26;padding:5
                                                        width:Math.min(180,implicitWidth)
                                                        contentItem:T {text:modelData.name;font.pixelSize:13;elide:Text.ElideMiddle}
                                                        background:Rectangle {color:crumb.hovered?app.hover:"transparent";radius:3}
                                                        onClicked:bridge.browse(modelData.path)
                                                    }
                                                }
                                            }
                                        }
                                    }
                                    Keys.onEscapePressed:{text=app.folder;disk.forceActiveFocus()}
                                }
                                Btn {
                                    Layout.preferredWidth:114;enabled:!app.atComputer&&!app.poolActive&&app.chosen.length>0
                                    text:app.tr("Add to Media Pool");onClicked:app.addSelection(false)
                                    contentItem:RowLayout {
                                        spacing:4
                                        Glyph {icon:"plus";pen:app.ink;Layout.preferredWidth:18;Layout.preferredHeight:20}
                                        T {text:app.tr("Media pool");Layout.fillWidth:true;Layout.minimumWidth:0;horizontalAlignment:Text.AlignHCenter;fontSizeMode:Text.HorizontalFit;minimumPixelSize:11}
                                    }
                                }
                                Btn {Layout.preferredWidth:36;text:"•••";onClicked:disk.menu(mapToItem(app,0,height))}
                            }
                            Gallery {id:disk;Layout.fillHeight:true;Layout.fillWidth:true}
                        }
                    }
                }
                Item {id:viewerSpace;Layout.fillWidth:true;Layout.fillHeight:true;Layout.preferredHeight:600;visible:app.edit}
                Divider {
                    id:poolDivider;name:"mediaPool";horizontal:true;visible:!app.edit
                    defaultSize:(centerPane.height-4)*.4;minimum:120;maximum:centerPane.height-144
                }
                Item {
                    id:mediaPoolSlot;visible:!app.edit
                    Layout.fillWidth:true;Layout.preferredHeight:poolDivider.size
                }
                Divider {
                    id:adjustDivider;name:"adjustments";horizontal:true;visible:adjustments.visible
                    defaultSize:180;minimum:152;maximum:Math.min(340,centerPane.height-200)
                }
                Card {
                    id:adjustments
                    Layout.fillWidth:true;Layout.preferredHeight:adjustDivider.size;visible:app.edit&&viewer.controls
                    enabled:!!app.current&&output.idx!==8&&!(app.single&&bridge.busy)
                    ColumnLayout {
                        anchors.fill:parent;anchors.margins:8;anchors.topMargin:6;anchors.bottomMargin:6;anchors.rightMargin:plot.visible?plot.width+20:8;spacing:2
                        component Adjustment:RowLayout {
                            id:adj
                            property int axis:0
                            property string label
                            property string unit
                            property int precision:2
                            property real low
                            property real high
                            property real value
                            signal change(real v)
                            T {text:adj.label;Layout.preferredWidth:adjustments.width<415?86:118;fontSizeMode:Text.HorizontalFit;minimumPixelSize:11}
                            Slide {
                                Layout.fillWidth:true;axis:adj.axis;from:adj.low;to:adj.high;value:adj.value
                                onPressedChanged:if(!pressed)app.dragVersions=null
                                onMoved:{
                                    const next=value
                                    if(pressed && !app.dragVersions && app.editing<0)
                                        app.dragVersions=app.syncSources(app.images)
                                    adj.change(next)
                                }
                                onAdjusted:next=>adj.change(next)
                            }
                            Field {
                                objectName:"adjustValue"+adj.axis
                                Layout.preferredWidth:86;implicitHeight:26;horizontalAlignment:Text.AlignRight
                                topPadding:0;bottomPadding:0;leftPadding:3;rightPadding:over?17:6
                                verticalAlignment:TextInput.AlignVCenter
                                font.family:"Ubuntu"
                                readonly property bool over:!activeFocus&&adj.value>adj.high
                                T {
                                    visible:parent.over;anchors.right:parent.right;anchors.rightMargin:3
                                    height:parent.height;text:"↑";font.family:"Segoe UI Symbol"
                                }
                                readonly property string number:adj.axis<2?app.brightness(adj.value,adj.axis===1):adj.value.toFixed(adj.precision)
                                readonly property string display:number+(adj.axis===0&&(adj.value>=100000||number.includes("E"))?"":adj.unit)
                                text:display
                                property bool dirty:false
                                onTextEdited:dirty=true
                                onActiveFocusChanged:if(activeFocus){dirty=false;text=number;selectAll()}
                                onEditingFinished:{
                                    const next=dirty?bridge.parse(adj.axis,text,-1):-1
                                    dirty=false
                                    if(next>=0)adj.change(next)
                                    text=Qt.binding(()=>display)
                                }
                                Keys.onReturnPressed:viewer.forceActiveFocus()
                                Keys.onEnterPressed:viewer.forceActiveFocus()
                                Keys.onEscapePressed:{dirty=false;viewer.forceActiveFocus()}
                            }
                            Item {
                                Layout.preferredWidth:26;Layout.preferredHeight:26
                                Tool {
                                    visible:adj.axis===0||adj.axis===3;anchors.fill:parent;kind:"eye";text:adj.label
                                    onPressedChanged:if(adj.axis===0)app.bypassLight=pressed;else if(adj.axis===3)app.bypassColor=pressed
                                }
                            }
                        }
                        Adjustment {axis:0;label:app.tr("Target peak");low:0;high:4000;unit:" nit";precision:0;value:app.target;onChange:v=>app.setDraft({absolute:true,target:v})}
                        Adjustment {axis:1;label:app.tr("Multiplier");low:0;high:8;unit:"×";value:app.multiplier;onChange:v=>app.setDraft({absolute:false,target:0,mult:v})}
                        Adjustment {axis:2;label:app.tr("Midtone follow");low:.05;high:.95;value:app.draft.follow;onChange:v=>app.setDraft({follow:v})}
                        RowLayout {
                            Layout.fillWidth:true;Layout.leftMargin:adjustments.width<415?91:123;Layout.rightMargin:31;spacing:4;uniformCellSizes:true
                            Repeater {
                                model:[.05,.20,.50,.80,.95]
                                delegate:Btn {required property real modelData;Layout.fillWidth:true;Layout.minimumWidth:0;horizontalPadding:1;implicitHeight:24;active:Math.abs(app.draft.follow-modelData)<.0001;text:modelData.toFixed(2);onClicked:app.setDraft({follow:modelData})}
                            }
                        }
                        Adjustment {axis:3;label:app.draft.boost>0&&app.target<=app.refPeak?app.tr("Boost (↑ only)"):app.tr("Color boost");low:0;high:100;unit:"%";precision:0;value:app.draft.boost*100;onChange:v=>app.setDraft({boost:v/100})}
                    }
                    Rectangle {
                        id:plot
                        anchors.right:parent.right;anchors.margins:8;anchors.verticalCenter:parent.verticalCenter
                        width:Math.min(adjustments.height-16,Math.max(146,adjustments.width-408))
                        height:width;color:app.light?app.shade("fafcfe"):app.shade("121418")
                        border.color:app.line;visible:adjustments.width>=554
                        readonly property vector4d params:output.idx===8?Qt.vector4d(app.refPeak,app.refPeak,.5,0):app.mapping
                        readonly property bool fp:app.workingFloat
                        onParamsChanged:graph.requestPaint()
                        onFpChanged:graph.requestPaint()
                        onVisibleChanged:if(visible)graph.requestPaint()
                        Canvas {
                            id:graph
                            property color stroke:app.light?app.shade("005ea0"):app.shade("6ec3ff")
                            onStrokeChanged:requestPaint()
                            x:34;y:12;width:plot.width-46;height:plot.height-34
                            onWidthChanged:requestPaint()
                            onHeightChanged:requestPaint()
                            onPaint:{
                                const c=getContext("2d")
                                c.reset()
                                c.lineWidth=1;c.setLineDash([3,3])
                                c.strokeStyle=app.light?app.shade("485468"):app.shade("a0acc0");c.globalAlpha=.274
                                c.beginPath()
                                for(const n of [203,1000]){
                                    const t=bridge.pq(n)
                                    c.moveTo(width*t,0);c.lineTo(width*t,height)
                                    c.moveTo(0,height*(1-t));c.lineTo(width,height*(1-t))
                                }
                                c.stroke()
                                c.setLineDash([1,2]);c.globalAlpha=.43
                                c.strokeStyle=app.light?app.shade("2b394a"):app.shade("bec6d4")
                                c.beginPath();c.moveTo(0,height);c.lineTo(width,0);c.stroke()
                                const px=width*bridge.pq(plot.params.x),py=height*(1-bridge.pq(plot.params.y))
                                c.strokeStyle=stroke;c.globalAlpha=.65;c.setLineDash([3,3])
                                c.beginPath()
                                if(plot.params.x>0&&plot.params.x<=10000){c.moveTo(px,0);c.lineTo(px,height)}
                                if(plot.params.x>0&&plot.params.y<=10000){c.moveTo(0,py);c.lineTo(width,py)}
                                c.stroke();c.setLineDash([]);c.globalAlpha=1
                                const values=bridge.curve(plot.params,plot.fp)
                                c.lineWidth=2;c.beginPath();c.moveTo(0,height*(1-values[0]))
                                for(let j=1;j<values.length;++j)c.lineTo(j*width/(values.length-1),height*(1-values[j]))
                                c.stroke()
                            }
                        }
                        Rectangle {
                            visible:plot.params.x>0&&plot.params.x<=10000&&plot.params.y<=10000
                            width:6;height:6;radius:3;color:app.light?app.shade("912d00"):app.shade("ffc8af")
                            x:graph.x+graph.width*bridge.pq(plot.params.x)-3
                            y:graph.y+graph.height*(1-bridge.pq(plot.params.y))-3
                        }
                        Repeater {
                            model:[["0",0],["203",203],["1k",1000],["10k",10000]]
                            delegate:Item {
                                required property var modelData
                                readonly property real t:bridge.pq(modelData[1])
                                T {font.pixelSize:11;width:31;height:20;horizontalAlignment:Text.AlignRight;y:graph.y+graph.height*(1-parent.t)-10;text:modelData[0]}
                                T {font.pixelSize:11;x:graph.x+graph.width*parent.t-width/2;y:graph.y+graph.height;height:22;text:modelData[0]}
                            }
                        }
                    }
                }
            }
            Divider {
                id:exportDivider;name:"export";visible:!app.edit||!viewer.rightFolded
                defaultSize:Math.min(334,app.width*.20)
                minimum:256;maximum:app.single?body.sideBudget:body.sideBudget-tasksDivider.size-(app.edit?editDivider.minimum:0)
            }
            Card {
                id:outputPanel;visible:!app.edit||!viewer.rightFolded
                Layout.preferredWidth:exportDivider.size;Layout.fillHeight:true
                ColumnLayout {
                    anchors.fill:parent;anchors.margins:11;anchors.topMargin:6;anchors.bottomMargin:6;spacing:8
                    Title {Layout.fillWidth:true;Layout.preferredWidth:1;fontSizeMode:Text.HorizontalFit;minimumPixelSize:11;text:app.single?app.tr("Export"):app.editing>=0?app.tr("Edit settings")+"   #"+(app.editing+1):app.tr("Export")+"    /    "+(app.poolActive?app.tr("Media pool"):app.tr("Files"))+"   "+app.images.length}
                    Flickable {
                        Layout.fillWidth:true;Layout.preferredHeight:Math.min(output.height,parent.height*0.63)
                        contentHeight:output.height;clip:true;boundsBehavior:Flickable.StopAtBounds
                        ScrollBar.vertical:ScrollBar{}
                        ColumnLayout {
                            id:output;width:parent.width;spacing:6;enabled:!bridge.busy
                            property int previous:0
                            property var direct:({})
                            property var gain:({})
                            property bool wasGain:false
                            property string autoSuffix:""
                            function updateSuffix(){
                                const h=transfer.currentIndex===1
                                const value=["_ultrahdr",h?"_hdr-hlg":"_hdr-pq16","_hdr-pq16",gm?"_gainmap":h?"_hlg16":"_pq16",
                                    "","","_scrgb-fp16","_linear","_gainmap"][idx]
                                const next=video?(gm?"_gainmap":(h?"_direct-hlg":"_direct-pq")+(parseInt(depth.currentText)||10)):value
                                if(suffix.text===autoSuffix)suffix.text=next
                                autoSuffix=next
                            }
                            function switchFormat(index) {
                                if(idx===index)return
                                const previousConfig=config()
                                const custom=suffix.text!==autoSuffix
                                app.formats[idx]=previousConfig
                                load(app.formats[index]||{idx:index})
                                useSuffix.checked=previousConfig.useSuffix
                                if(custom)suffix.text=previousConfig.suffixText
                            }
                            function storeEncoding(){
                                if(gm)gain=encoding();else direct=encoding()
                            }
                            function encoding(){
                                return {depth:parseInt(depth.currentText)||10,chroma:chroma.currentText.replace(/:/g,""),gamut:gamut.currentText==="Display P3"?1:0}
                            }
                            function loadEncoding(c){
                                const p3=c.gamut===1||c.gamut==="p3"||(c.gamut===undefined&&gm)
                                gamut.currentIndex=Math.max(0,gamut.find(p3?"Display P3":"Rec.2020"))
                                const sampling=c.chroma||(gm&&idx===5?"420":"444")
                                chroma.currentIndex=Math.max(0,["444","422","420"].indexOf(sampling))
                                depth.currentIndex=Math.max(0,depth.find((c.depth||10)+"-bit"))
                            }
                            function recallEncoding(){
                                loadEncoding(gm?gain:direct)
                                wasGain=gm
                                updateSuffix()
                            }
                            function load(c){
                                const i=c.idx||0
                                format.currentIndex=format.ids.indexOf(i);previous=i
                                transfer.currentIndex=c.gm?2:c.hlg?1:0
                                loadEncoding(c)
                                space.currentIndex=Math.max(0,["rec2020","aces","acescg","p3","prophoto","srgb"].indexOf(c.gamut))
                                precision.currentIndex=c.float32?1:0
                                resolution.currentIndex=Math.max(0,[4,2,1].indexOf(c.scale||1))
                                channels.currentIndex=c.mono?0:1
                                extract.currentIndex=Math.max(0,["original","png","tiff","jpeg"].indexOf(c.extract))
                                lossless.checked=compressed||(i===3||i===6)&&(c.lossless??true)
                                quality.value=c.quality??(i===5?90:95)
                                level.value=c.compression??(i===2?6:4)
                                compressionChoice.currentIndex=c.uncompressed?1:0
                                copyExif=c.exif??true;copyXmp=c.xmp??true
                                direct=c.direct||{}
                                gain=c.gain||{}
                                wasGain=gm
                                storeEncoding()
                                updateSuffix()
                                suffix.text=c.suffixText??c.suffix??autoSuffix
                                useSuffix.checked=c.useSuffix??true
                            }
                            readonly property int idx:previous
                            readonly property bool video:idx===4||idx===5
                            readonly property bool rep:video||idx===3
                            readonly property bool gm:rep&&transfer.currentIndex===2
                            property bool copyExif:true
                            property bool copyXmp:true
                            readonly property bool compressed:idx===1||idx===2||idx===7
                            function config(){
                                return {idx,direct:gm?direct:encoding(),gain:gm?encoding():gain,overwrite:overwrite.currentIndex===1,useSuffix:useSuffix.checked,suffixText:suffix.text,mode:["ultrahdr","png-pq16","tiff-pq16","jxl-pq16","avif-pq10","heif-pq10","jxr-scrgb-fp16","exr","gainmap-extract"][idx],
                                    label:format.label(format.textAt(format.ids.indexOf(idx))),base:app.images.length===1?baseName.text:"",suffix:useSuffix.checked?suffix.text:"",folder:app.outFolder,
                                    gamut:idx===0?"p3":idx===7?["rec2020","aces","acescg","p3","prophoto","srgb"][space.currentIndex]:(idx===1||idx===2||rep)&&gamut.currentText==="Display P3"?"p3":"rec2020",
                                    gm:gm,hlg:(rep||idx===1)&&transfer.currentIndex===1,scale:[4,2,1][resolution.currentIndex],
                                    mono:idx===0&&channels.currentIndex===0,quality:Math.round(quality.value),lossless:compressed||((idx===3||idx===6)&&lossless.checked),
                                    depth:video?parseInt(depth.currentText):10,chroma:video?chroma.currentText.replace(/:/g,""):"",float32:precision.currentIndex===1,
                                    compression:Math.round(level.value),uncompressed:compressionChoice.currentIndex===1,extract:["original","png","tiff","jpeg"][extract.currentIndex],
                                    exif:copyExif,xmp:copyXmp}
                            }
                            Choice {
                                id:format;objectName:"outputFormat";Layout.fillWidth:true
                                // Display order is shared with Android. The saved Quick format IDs stay stable.
                                readonly property var ids:[0,1,4,5,3,2,6,7,8]
                                translateOptions:true
                                model:["Ultra HDR JPEG","HDR PNG","HDR AVIF","HDR HEIF","JPEG XL","HDR TIFF","JPEG XR FP16","OpenEXR","Extract Gain Map"]
                                onActivated:index=>output.switchFormat(ids[index])
                            }
                            Choice {
                                id:space;visible:output.idx===7;Layout.fillWidth:true;translateOptions:true
                                model:["Linear Rec.2020","ACES","ACEScg","Linear Display P3","Linear ProPhoto RGB","Linear sRGB"]
                            }
                            RowLayout {
                                visible:output.idx!==6&&output.idx!==8
                                Choice {
                                    id:gamut;Layout.fillWidth:true;visible:output.idx!==7
                                    onActivated:output.storeEncoding()
                                    model:output.idx===0?["Display P3"]:output.gm?["Display P3","Rec.2020"]:["Rec.2020","Display P3"]
                                }
                                Choice {
                                    id:transfer;Layout.fillWidth:true;visible:output.rep||output.idx===1;translateOptions:true
                                    model:output.rep?["PQ / ST2084","HLG","Gain Map"]:["PQ / ST2084","HLG"]
                                    onActivated:{if(output.wasGain!==output.gm)output.recallEncoding();else output.updateSuffix()}
                                }
                                Choice {id:precision;Layout.fillWidth:true;visible:output.idx===7;model:["FP16","FP32"]}
                                Choice {
                                    id:compressionChoice;Layout.fillWidth:true;visible:output.idx===7||output.idx===2
                                    translateOptions:true;model:["Deflate","Uncompressed"]
                                }
                            }
                            RowLayout {
                                visible:output.video
                                Choice {
                                    id:depth;Layout.fillWidth:true;onActivated:{output.storeEncoding();output.updateSuffix()}
                                    model:output.gm&&output.idx===5?["8-bit","10-bit","12-bit"]:["10-bit","12-bit"]
                                }
                                Choice {id:chroma;Layout.fillWidth:true;onActivated:output.storeEncoding();model:["4:4:4","4:2:2","4:2:0"]}
                            }
                            Choice {id:extract;Layout.fillWidth:true;visible:output.idx===8;translateOptions:true;model:["Format: Original","Format: PNG","Format: TIFF","Format: JPEG"]}
                            RowLayout {
                                visible:output.idx===0||output.gm
                                Choice {
                                    id:resolution;Layout.fillWidth:true;Layout.preferredWidth:172;translateOptions:true
                                    model:["Gain map: 1/4","Gain map: 1/2","Gain map: Full resolution"]
                                    displayText:width<172&&currentIndex===2?app.tr("Gain Map")+" 1/1":label(currentText)
                                }
                                Choice {
                                    id:channels;visible:output.idx===0;Layout.fillWidth:true;Layout.preferredWidth:122;translateOptions:true
                                    model:["Channels: Mono","Channels: RGB"]
                                    displayText:width<122?(currentIndex===0?app.tr("Mono"):"RGB"):label(currentText)
                                }
                            }
                            RowLayout {
                                spacing:6
                                Check {id:lossless;Layout.fillWidth:true;text:app.tr("Lossless");enabled:output.idx===3||output.idx===6}
                                Check {
                                    id:exif;Layout.fillWidth:true;text:"EXIF"
                                    mixed:output.idx!==8&&app.mixedFrames&&output.copyExif
                                    checked:output.idx!==8&&!app.draft.frame&&output.copyExif
                                    enabled:output.idx!==8&&!app.draft.frame;onToggled:output.copyExif=checked
                                }
                                Check {
                                    id:xmp;Layout.fillWidth:true;text:"XMP"
                                    mixed:output.idx!==8&&app.mixedFrames&&output.copyXmp
                                    checked:output.idx!==8&&!app.draft.frame&&output.copyXmp
                                    enabled:output.idx!==8&&!app.draft.frame;onToggled:output.copyXmp=checked
                                }
                                Check {
                                    id:exportFrame;Layout.fillWidth:true;text:app.tr("Frame")
                                    mixed:output.idx!==8&&app.mixedFrames
                                    enabled:output.idx!==8&&(!app.poolActive||app.images.length>0||app.editing>=0)
                                    checked:output.idx!==8&&app.draft.frame>0;onClicked:app.toggleFrame()
                                }
                            }
                            RowLayout {
                                visible:output.idx!==8||extract.currentIndex===3
                                enabled:output.compressed?output.idx===1||compressionChoice.currentIndex===0:!lossless.checked
                                T {id:qualityTitle;text:output.compressed?app.tr("Compression"):app.tr("Quality");color:app.muted}
                                Slide {id:quality;opacity:enabled?1:.45;Layout.fillWidth:true;from:1;to:100;stepSize:1;value:95;visible:!output.compressed}
                                Slide {id:level;opacity:enabled?1:.45;axis:5;Layout.fillWidth:true;from:1;to:9;stepSize:1;value:4;visible:output.compressed}
                                T {Layout.preferredWidth:40;color:enabled?app.ink:app.muted;horizontalAlignment:Text.AlignRight;text:output.compressed?level.value:Math.round(quality.value)+"%"}
                            }
                            RowLayout {
                                visible:!app.single
                                Check {
                                    id:sourceFolder;checked:!app.outFolder&&!destination.visible;text:app.tr("Source folder")
                                    onToggled:{
                                        if(checked){app.lastFolder=app.outFolder;app.outFolder=""}
                                        else if(app.lastFolder)app.outFolder=app.lastFolder
                                        else destination.open()
                                    }
                                }
                                Btn {text:app.tr("Choose…");onClicked:destination.open()}
                                T {
                                    Layout.fillWidth:true;Layout.preferredWidth:1
                                    text:app.outFolder||(app.current?app.current.path.substring(0,app.current.path.lastIndexOf("/")+1):app.tr("Source folder"))
                                    elide:Text.ElideMiddle;color:app.muted
                                    HoverHandler {id:folderHover}
                                    ToolTip.visible:folderHover.hovered;ToolTip.text:text
                                }
                            }
                            RowLayout {
                                visible:!app.single
                                NameField {id:baseName;Layout.fillWidth:true;enabled:app.images.length===1;placeholderText:app.tr("Source name")}
                                NameField {id:suffix;enabled:useSuffix.checked;text:"_ultrahdr";Layout.preferredWidth:106}
                            }
                            RowLayout {
                                visible:!app.single
                                Choice {
                                    id:overwrite;Layout.fillWidth:true;translateOptions:true
                                    model:["If file exists: auto-number","If file exists: overwrite"]
                                    displayText:width<176?app.tr(currentIndex===0?"Auto-number":"Overwrite"):label(currentText)
                                }
                                Check {id:useSuffix;Layout.preferredWidth:95;checked:true;text:app.tr("Use suffix")}
                            }
                        }
                    }
                    RowLayout {
                        id:exportActions;visible:!app.single;Layout.fillWidth:true;uniformCellSizes:true
                        enabled:app.images.length>0&&!bridge.busy&&!app.inputPending&&(!app.allFailed||app.editing>=0)
                        Btn {id:queueButton;enabled:!app.allFailed;primary:app.editing>=0;Layout.fillWidth:true;Layout.preferredWidth:1;text:app.editing>=0?app.tr("Apply"):app.tr("Add to queue");onClicked:app.enqueue(false)}
                        Btn {id:exportButton;Layout.fillWidth:true;Layout.preferredWidth:1;text:app.editing>=0?app.tr("Cancel"):app.tr("Export now");primary:app.editing<0;onClicked:app.editing>=0?app.finishEdit():app.enqueue(true)}
                    }
                    Btn {
                        id:saveButton;objectName:"saveAs";visible:app.single;primary:true;Layout.fillWidth:true
                        enabled:!!app.details.width&&app.photo.ready&&!app.inputPending&&!bridge.busy&&
                            (output.idx!==8||!!app.details.gainMapPresent)
                        text:bridge.busy?bridge.progress+"%":app.tr("Save as…")
                        onClicked:{app.forceActiveFocus();saveDialog.prepare();saveDialog.open()}
                    }
                    T {
                        Layout.fillWidth:true;Layout.preferredWidth:1;visible:app.single&&!!text
                        readonly property bool missing:output.idx===8&&!!app.details.width&&!app.details.gainMapPresent
                        text:app.saveError||(missing?app.tr("No gain map"):app.savedPath?app.tr("Saved")+"  "+app.savedPath:"")
                        color:app.saveError||missing?app.shade("ef796e"):app.shade("70d692")
                        elide:Text.ElideMiddle
                        ToolTip.visible:messageHover.hovered&&truncated;ToolTip.text:text
                        HoverHandler {id:messageHover}
                    }
                    T {
                        Layout.fillWidth:true;visible:app.allFailed;color:app.shade("e97872")
                        text:app.tr("Inspection failed")
                    }
                    Line{}
                    Title {text:app.tr("Details")}
                    Flickable {
                        id:detailsScroll;objectName:"details"
                        Layout.fillWidth:true;Layout.fillHeight:true;clip:true;contentHeight:reportColumn.height
                        boundsBehavior:Flickable.StopAtBounds
                        ScrollBar.vertical:ScrollBar {}
                        TextEdit {
                            id:reportColumn;width:detailsScroll.width-12
                            readOnly:true;selectByMouse:true;wrapMode:TextEdit.Wrap
                            textFormat:TextEdit.RichText;text:app.formattedReport()
                            selectionColor:app.selected;selectedTextColor:app.ink
                            persistentSelection:context.visible
                            onTextChanged:deselect()
                            TapHandler {
                                acceptedButtons:Qt.RightButton
                                onTapped:(point,button)=>{
                                    context.show(reportColumn.mapToItem(app,point.position.x,point.position.y),[
                                        {label:app.tr("Copy"),enabled:true,hotkey:"Ctrl+C",fn:()=>{
                                            if(!reportColumn.selectedText.length)reportColumn.selectAll()
                                            reportColumn.copy()
                                        }}
                                    ])
                                }
                            }
                        }
                    }
                }
            }
            Divider {
                id:tasksDivider;name:"tasks";visible:!app.single&&(!app.edit||!viewer.rightFolded)
                defaultSize:Math.min(304,app.width*.15)
                minimum:192;maximum:body.sideBudget-exportDivider.minimum-(app.edit?editDivider.minimum:0)
            }
            Card {
                id:tasksPanel;visible:!app.single&&(!app.edit||!viewer.rightFolded)
                Layout.preferredWidth:tasksDivider.size;Layout.fillHeight:true
                ColumnLayout {
                    anchors.fill:parent;anchors.margins:9;anchors.topMargin:6;anchors.bottomMargin:6;spacing:8
                    RowLayout {
                        Title {Layout.fillWidth:true;Layout.preferredWidth:1;fontSizeMode:Text.HorizontalFit;minimumPixelSize:11;text:app.tr("Tasks")+"  "+app.jobs.length}
                        Btn {Layout.preferredWidth:36;text:"•••";onClicked:app.taskMenu(-1,mapToItem(app,0,height))}
                        Btn {Layout.preferredWidth:88;text:bridge.busy?app.tr("Stop"):app.tr("Start all");enabled:!app.inputPending&&app.editing<0&&(bridge.busy||app.jobs.some(j=>j.state==="pending"));onClicked:bridge.busy?bridge.cancel():bridge.start(0,false)}
                    }
                    ListView {
                        id:tasks;objectName:"tasks"
                        Layout.fillHeight:true;Layout.fillWidth:true;clip:true;spacing:5;model:app.jobs.length
                        currentIndex:-1; keyNavigationEnabled:true
                        ScrollBar.vertical:ScrollBar{}
                        property int dropIndex:-1
                        readonly property int rowHeight:90
                        function insertion(y){
                            return Math.max(0,Math.min(count,Math.floor((y+contentY-originY+rowHeight/2+spacing)/(rowHeight+spacing))))
                        }
                        function drop(from,gap){move(from,gap>from?gap-1:gap)}
                        function move(a,b){
                            if(bridge.busy||a<0||a>=count||b<0||b>=count||a===b)return
                            const i=app.editing
                            bridge.reorder(a,b)
                            if(i===a)app.editing=b
                            else if(a<i&&i<=b)--app.editing
                            else if(b<=i&&i<a)++app.editing
                            currentIndex=b
                            positionViewAtIndex(b,ListView.Contain)
                        }
                        function canRemove(i){return !bridge.busy&&i>=0&&i<count&&i!==app.editing}
                        readonly property bool canRemoveAll:!bridge.busy&&app.editing<0&&count>0
                        readonly property bool canRemoveFinished:!bridge.busy&&app.jobs[app.editing]?.state!=="done"&&
                            app.jobs.some(j=>j.state==="done")
                        function removeAll(){if(canRemoveAll)bridge.remove(-1)}
                        function removeJob(i){
                            if(!canRemove(i))return
                            bridge.remove(i)
                            if(i<app.editing)--app.editing
                        }
                        function removeFinished(){
                            if(!canRemoveFinished)return
                            const i=app.editing
                            const before=i>0?app.jobs.slice(0,i).filter(j=>j.state==="done").length:0
                            bridge.removeCompleted()
                            if(app.editing>=0)app.editing-=before
                        }
                        function open(i){const j=app.jobs[i];if(j?.state==="done"&&bridge.exists(j.output))bridge.open(j.output)}
                        Keys.onPressed:e=>{
                            if(!app.workspaceInput)return
                            const mods=e.modifiers&~Qt.KeypadModifier
                            const plain=mods===Qt.NoModifier
                            if(plain&&[Qt.Key_Delete,Qt.Key_Return,Qt.Key_Enter,Qt.Key_F2].includes(e.key)){
                                e.accepted=true
                                if(e.isAutoRepeat||currentIndex<0)return
                                if(e.key===Qt.Key_Delete)removeJob(currentIndex)
                                else if(e.key===Qt.Key_F2)app.editTask(currentIndex)
                                else open(currentIndex)
                                return
                            }
                            if((plain&&e.key===Qt.Key_Menu)||(e.key===Qt.Key_F10&&mods===Qt.ShiftModifier)){
                                const p=currentItem?currentItem.mapToItem(app,12,currentItem.height/2):mapToItem(app,0,0)
                                app.taskMenu(currentIndex,p);e.accepted=true
                            }
                            if(mods===Qt.ControlModifier&&(e.key===Qt.Key_Up||e.key===Qt.Key_Down)&&currentIndex>=0){
                                move(currentIndex,currentIndex+(e.key===Qt.Key_Up?-1:1));e.accepted=true
                            }
                        }
                        TapHandler {
                            acceptedButtons:Qt.RightButton|Qt.LeftButton
                            onTapped:(ev,b)=>{
                                let p=ev.position
                                if(tasks.indexAt(p.x,p.y+tasks.contentY)>=0)return
                                tasks.currentIndex=-1
                                if(b===Qt.RightButton)app.taskMenu(-1,tasks.mapToItem(app,p.x,p.y))
                            }
                        }
                        delegate:Rectangle {
                            id:task
                            readonly property var job:app.jobs[index]||({label:"",progress:0,state:"pending"})
                            required property int index
                            width:tasks.width-8;height:tasks.rowHeight;radius:4
                            color:index===tasks.currentIndex?app.selected:app.base
                            border.color:app.editing===index?app.blue:"transparent"
                            Column {
                                x:9;y:7;width:parent.width-18;spacing:6
                                T {width:parent.width;elide:Text.ElideMiddle;text:task.job.label}
                                T {width:parent.width;elide:Text.ElideMiddle;color:app.muted;text:task.job.name+(task.job.error?" — "+task.job.error:" → "+(task.job.output||task.job.proposed||""));font.pixelSize:12}
                                T {width:parent.width-70;color:task.job.state==="done"?app.shade("70d692"):task.job.state==="failed"?app.shade("e97872"):app.muted
                                   text:({pending:app.tr("Pending"),running:task.job.progress+"%",done:app.tr("Complete"),failed:app.tr("Failed"),skipped:app.tr("Skipped"),cancelled:app.tr("Cancelled")})[task.job.state]||""}
                            }
                            Rectangle {height:2;anchors.bottom:parent.bottom;width:parent.width*task.job.progress/100;color:app.blue}
                            Rectangle {
                                readonly property bool last:tasks.dropIndex===tasks.count && task.index===tasks.count-1
                                visible:tasks.dropIndex===task.index||last
                                y:last?parent.height-height:task.index?-3:0
                                height:2;width:parent.width;color:app.blue
                            }
                            MouseArea {
                                anchors.fill:parent;acceptedButtons:Qt.LeftButton|Qt.RightButton
                                preventStealing:true;hoverEnabled:true
                                ToolTip.visible:containsMouse&&!pressed&&!!ToolTip.text
                                ToolTip.delay:650
                                ToolTip.text:[task.job.label,task.job.path,task.job.output||task.job.proposed,task.job.error].filter(Boolean).join("\n")
                                property real start
                                onPressed:e=>{tasks.currentIndex=task.index;tasks.forceActiveFocus();start=mapToItem(tasks,0,e.y).y}
                                onPositionChanged:e=>{
                                    if(!(pressedButtons&Qt.LeftButton)||bridge.busy)return
                                    const y=mapToItem(tasks,0,e.y).y
                                    if(Math.abs(y-start)<6&&tasks.dropIndex<0)return
                                    if(y<24||y>tasks.height-24)tasks.contentY=Math.max(tasks.originY,Math.min(tasks.originY+tasks.contentHeight-tasks.height,tasks.contentY+(y<24?-14:14)))
                                    tasks.dropIndex=tasks.insertion(y)
                                }
                                onCanceled:tasks.dropIndex=-1
                                onReleased:e=>{
                                    if(e.button===Qt.RightButton)app.taskMenu(task.index,mapToItem(app,e.x,e.y))
                                    else if(tasks.dropIndex>=0)tasks.drop(task.index,tasks.dropIndex)
                                    tasks.dropIndex=-1
                                }
                                onDoubleClicked:e=>{if(e.button===Qt.LeftButton)tasks.open(task.index)}
                            }
                            Row {
                                anchors.right:parent.right;anchors.rightMargin:6;y:54;spacing:4
                                enabled:!bridge.busy
                                Tool {kind:"pencil";enabled:app.editing<0;text:app.tr("Edit settings");onClicked:app.editTask(task.index)}
                                Btn {Layout.preferredHeight:28;enabled:tasks.canRemove(task.index);text:"×";Accessible.name:app.tr("Delete task");onClicked:tasks.removeJob(task.index)}
                            }
                        }
                    }
                }
            }
        }
        Divider {
            id:activityDivider;visible:!app.single;name:"activity";horizontal:true;folded:app.collapsed
            defaultSize:115;minimum:64;maximum:app.height-414
            onExpand:app.collapsed=false
        }
        Card {
            id:activityPanel;visible:!app.single
            Layout.fillWidth:true;Layout.preferredHeight:app.collapsed?32:activityDivider.size
            ColumnLayout {
                anchors.fill:parent;anchors.leftMargin:12;anchors.rightMargin:12;spacing:0
                RowLayout {
                    Row {
                        id:activityTitle
                        spacing:5;Layout.preferredHeight:30;Layout.rightMargin:8
                        readonly property color ink:activityHover.hovered?app.blue:app.ink
                        Canvas {
                            width:16;height:16;anchors.verticalCenter:parent.verticalCenter
                            property bool folded:app.collapsed
                            property color stroke:activityTitle.ink
                            onStrokeChanged:requestPaint()
                            onFoldedChanged:requestPaint()
                            onPaint:{
                                const c=getContext("2d")
                                c.reset()
                                c.lineWidth=1.65;c.lineCap="round";c.lineJoin="round";c.strokeStyle=stroke
                                c.beginPath()
                                if(folded){c.moveTo(6,4);c.lineTo(10,8);c.lineTo(6,12)}
                                else {c.moveTo(4,6.5);c.lineTo(8,10.5);c.lineTo(12,6.5)}
                                c.stroke()
                            }
                        }
                        Title {height:30;color:activityTitle.ink;text:app.tr("Activity")}
                        HoverHandler {id:activityHover;cursorShape:Qt.PointingHandCursor}
                        TapHandler {onTapped:app.collapsed=!app.collapsed}
                        Accessible.role:Accessible.Button
                        Accessible.name:app.tr("Activity")
                        Accessible.onPressAction:app.collapsed=!app.collapsed
                    }
                    T {Layout.fillWidth:true;elide:Text.ElideMiddle;text:bridge.stage;color:app.muted}
                    T {visible:bridge.busy;text:bridge.progress+"%"}
                }
                Item {
                    Layout.fillWidth:true;Layout.fillHeight:true;visible:!app.collapsed
                    Layout.bottomMargin:app.collapsed?0:6
                    FontMetrics {id:logMetrics;font:activity.font}
                    Flickable {
                        id:activityScroll;width:parent.width
                        readonly property int row:Math.ceil(logMetrics.lineSpacing)
                        height:Math.max(0,Math.floor((parent.height-4)/row)*row)
                        anchors.verticalCenter:parent.verticalCenter
                        onHeightChanged:Qt.callLater(()=>contentY=Math.max(0,activity.height-height))
                        clip:true;contentHeight:activity.height;boundsBehavior:Flickable.StopAtBounds
                        ScrollBar.vertical:ScrollBar{}
                        TextEdit {
                            id:activity;objectName:"activity";width:parent.width-14
                            font.family:app.typeface(text);font.pixelSize:14
                            textFormat:TextEdit.PlainText;wrapMode:TextEdit.Wrap
                            readOnly:true;selectByMouse:true;color:app.ink
                            Component.onCompleted:text=app.ready
                        }
                    }
                }
            }
        }
    }

    Card {
        parent:app.edit?editPoolSlot:mediaPoolSlot
        anchors.fill:parent
        ColumnLayout {
            anchors.fill:parent;anchors.margins:9;anchors.topMargin:6;anchors.bottomMargin:6;spacing:6
            GridLayout {
                id:poolHeader;Layout.fillWidth:true
                readonly property bool stacked:app.edit&&width<168
                columns:stacked?2:app.edit?3:4
                Title {Layout.columnSpan:poolHeader.stacked?2:1;Layout.fillWidth:true;Layout.preferredWidth:1;fontSizeMode:Text.HorizontalFit;minimumPixelSize:11
                       text:(app.edit&&!poolHeader.stacked&&parent.width<220?app.tr("Media"):app.tr("Media pool"))+"  "+app.pool.length}
                Btn {id:addFiles;Layout.fillWidth:poolHeader.stacked;Layout.preferredWidth:app.edit?78:98
                     text:app.edit?app.tr("Add Files"):app.tr("Add files");onClicked:picker.open()}
                Btn {Layout.preferredWidth:84;visible:!app.edit;text:app.tr("Remove");enabled:app.poolActive&&app.chosen.length&&!bridge.busy&&!app.inputPending;onClicked:app.removeSelected()}
                Btn {id:poolMore;Layout.preferredWidth:36;text:"•••";onClicked:media.menu(mapToItem(app,0,height))}
            }
            Gallery {id:media;inPool:true;Layout.fillHeight:true;Layout.fillWidth:true}
        }
    }
    Card {
        id:viewer
        visible:app.peek||app.edit
        radius:app.peek?0:4
        readonly property bool shortPanel:!app.peek&&height<280
        readonly property int inset:width<340?6:9
        readonly property int buttonSize:shortPanel?26:30
        readonly property int gap:width<340?3:width<554?4:5
        readonly property int barPadding:app.peek?4:shortPanel?3:6
        component PreviewTool:Tool {
            implicitHeight:viewer.buttonSize
            implicitWidth:implicitHeight
            Layout.preferredWidth:implicitWidth
            Layout.preferredHeight:implicitHeight
        }
        readonly property point corner:Qt.point(viewerSpace.x + viewerSpace.parent.x + viewerSpace.parent.parent.x,viewerSpace.y + viewerSpace.parent.y + viewerSpace.parent.parent.y)
        x:app.peek?0:corner.x;y:app.peek?0:corner.y
        width:app.peek?app.width:viewerSpace.width;height:app.peek?app.height:viewerSpace.height
        property bool leftFolded:false
        property bool rightFolded:false
        property var geometry:null
        property int frameId:0
        property int scopeId:0
        property int scopeMode:0
        property int lastScope:1
        property var pin:null
        property var cursor:null
        onScopeModeChanged:{
            if(scopeMode) lastScope=scopeMode
            else scopeId=0
            app.updatePreview()
        }
        onProbeChanged:if(!probe)pin=null
        function sync() {
            if(app.leaving||!app.previewKey)return
            bridge.refreshScope(photo.mapping,app.peek?0:scopeMode,app.resolutionMode,scopePlot.physicalSize,scopePlot.dpr)
            if(!hit.comparing)bridge.refreshFrame(photo.bypass?{}:app.draft,photo.mapping)
        }
        PhotoZoom {id:magnifier;enabled:!app.leaving;image:app.photo;sourceWidth:app.details.width||0}
        readonly property real fitScale:magnifier.fitScale
        readonly property real nativeScale:magnifier.nativeScale
        readonly property real zoom:magnifier.zoom
        function clampPan(){if(!app.leaving)magnifier.clampPan()}
        function reset(){magnifier.reset();cursor=null}
        function setZoom(scale){magnifier.setZoom(scale)}
        function point(x,y){
            const w=photo.rendered.width*zoom, h=photo.rendered.height*zoom
            const f=photo.rendered.fbox
            return Qt.point(((x-viewport.width/2-photo.x)/w+.5-f.x)/f.z,
                            ((y-viewport.height/2-photo.y)/h+.5-f.y)/f.w)
        }
        function inside(p){
            if(!(p.x>=0&&p.y>=0&&p.x<1&&p.y<1))return false
            const f=photo.rendered.fbox,r=photo.rendered.fprm.x
            const dx=Math.max(0,r-Math.min(p.x,1-p.x)*f.z*photo.ratio)
            const dy=Math.max(0,r-Math.min(p.y,1-p.y)*f.w)
            return dx*dx+dy*dy<=r*r
        }
        function readPoint(){
            if(!probe||app.peek||!photo.ready||!app.current||(!pin&&!cursor))return []
            const p=pin||point(cursor.x,cursor.y)
            return bridge.sample(inside(p)?p.x:-1,p.y,photo.mapping)
        }
        property bool controls:true
        property bool probe:false
        readonly property var reading:readPoint()
        function typedZoom(text){
            const s=text.replace(/\s/g,"").replace(/%$/,"").replace(",",".")
            if(s.toLowerCase()==="fit"||s===magnification.model[0]){reset();return}
            if(!/^\+?(\d+(\.\d*)?|\.\d+)$/.test(s))return
            const scale=Number(s)/100
            if(scale>=Math.min(.01,fitScale)&&scale<=Math.max(16,fitScale))setZoom(scale)
        }
        Rectangle {
            id:peekBar
            z:2;width:parent.width;height:tools.height;anchors.bottom:parent.bottom;color:app.panel
            visible:app.peek&&(bottomHover.hovered||magnification.popup.visible||zoomEdit.activeFocus)
        }
        Item {
            anchors.bottom:parent.bottom;width:parent.width;height:tools.height;z:4;visible:app.peek
            HoverHandler {id:bottomHover}
        }
        Item {
            id:heading
            width:parent.width;visible:!app.peek
            readonly property int pad:viewer.shortPanel?3:9
            readonly property int extra:stacked?(viewer.shortPanel?21:25):0
            // Reserve room for the peak readout so changing digits cannot resize the image.
            readonly property bool stacked:previewSpace.width<previewTitle.implicitWidth+previewLabels.spacing+Math.max(176,minimumReading.advanceWidth)
            TextMetrics {
                id:minimumReading
                font.family:summary.font.family; font.pixelSize:summary.minimumPixelSize
                text:summary.text
            }
            height:pad+extra+viewer.buttonSize+viewer.barPadding
            RowLayout {
                id:previewActions
                x:viewer.inset;y:heading.pad+heading.extra
                width:parent.width-2*x;height:viewer.buttonSize;spacing:viewer.gap
                PreviewTool {visible:!app.single;kind:viewer.leftFolded?"right":"left";onClicked:viewer.leftFolded=!viewer.leftFolded}
                Item {id:previewSpace;Layout.fillWidth:true;Layout.minimumWidth:0}
                Row {
                    id:frameSwitch
                    spacing:-1;enabled:adjustments.enabled
                    Btn {
                        id:frameToggle
                        implicitHeight:viewer.buttonSize;implicitWidth:Math.max(52,contentItem.implicitWidth+16)
                        joinRight:true;z:activeFocus?1:0
                        active:app.draft.frame>0;text:app.tr("Frame")
                        onClicked:app.toggleFrame()
                        TapHandler{acceptedButtons:Qt.RightButton;onTapped:frame.open()}
                    }
                    PreviewTool {id:frameArrow;joinLeft:true;kind:"down";text:app.tr("Photo Frame");onClicked:frame.open()}
                }
                PreviewTool {id:scopeButton;kind:"scope";text:app.tr("Histogram");active:viewer.scopeMode!==0;onClicked:viewer.scopeMode=active?0:viewer.lastScope}
                PreviewTool {kind:"probe";text:app.tr("Probe");active:viewer.probe;onClicked:viewer.probe=!viewer.probe}
                PreviewTool {id:resetLightButton;kind:"reset";enabled:adjustments.enabled;text:app.tr("Reset");onClicked:app.resetAdjustments()}
                PreviewTool {visible:!app.single;kind:viewer.rightFolded?"left":"right";onClicked:viewer.rightFolded=!viewer.rightFolded}
            }
            RowLayout {
                id:previewLabels
                x:previewActions.x+(heading.stacked?0:previewSpace.x)
                y:heading.pad
                width:heading.stacked?previewActions.width:previewSpace.width
                height:heading.stacked?20:viewer.buttonSize
                spacing:8
                Title {
                    id:previewTitle
                    text:bridge.interpreting?app.tr("Inspecting…"):app.tr("Preview")
                    fontSizeMode:Text.HorizontalFit;minimumPixelSize:11
                }
                T {
                    id:summary
                    Layout.fillWidth:true;visible:!!text
                    horizontalAlignment:Text.AlignRight;fontSizeMode:Text.HorizontalFit;minimumPixelSize:11
                    text:!photo.ready||!app.current?"":output.idx===8?app.tr("Extract Gain Map"):(app.sourceSdr?"SDR":!app.measuredPeak&&app.refPeak?"Max":"P99.95")+
                         " "+app.brightness(app.refPeak)+" → "+app.brightness(app.target)+" nit ("+app.brightness(app.multiplier,true)+"×)"
                }
            }
        }
        RowLayout {
            id:tools;width:parent.width;visible:!app.peek||peekBar.visible;height:viewer.buttonSize+2*viewer.barPadding
            z:3;y:viewer.height-height
            spacing:viewer.gap
            PreviewTool {id:adjustToggle;Layout.leftMargin:viewer.inset;visible:!app.peek;kind:viewer.controls?"down":"up";onClicked:viewer.controls=!viewer.controls}
            Item {Layout.fillWidth:true}
            Choice {
                id:magnification
                Layout.preferredWidth:150;Layout.minimumWidth:100;Layout.preferredHeight:viewer.buttonSize
                enabled:photo.ready&&!!app.details.width
                model:[app.tr("Fit"),"25%","50%","100%","200%","400%"]
                displayText:viewer.nativeScale?Number((viewer.nativeScale*100).toFixed(2))+"%":
                    !enabled?model[0]:model[0]+" ("+(viewer.fitScale*100).toFixed(1)+"%)"
                contentItem:TextInput {
                    id:zoomEdit;clip:true;color:app.ink;selectByMouse:true
                    font.family:app.typeface(magnification.displayText);font.pixelSize:14
                    verticalAlignment:TextInput.AlignVCenter
                    property bool dirty:false
                    text:magnification.displayText
                    onTextEdited:dirty=true
                    onActiveFocusChanged:{
                        if(activeFocus){dirty=false;selectAll()}
                        else {
                            if(dirty)viewer.typedZoom(text)
                            dirty=false
                            text=Qt.binding(()=>magnification.displayText)
                            deselect()
                        }
                    }
                    Keys.onReturnPressed:viewer.forceActiveFocus()
                    Keys.onEnterPressed:viewer.forceActiveFocus()
                    Keys.onEscapePressed:{dirty=false;viewer.forceActiveFocus()}
                }
                onActivated:i=>{
                    if(!i)viewer.reset()
                    else viewer.setZoom(parseFloat(model[i])/100)
                }
            }
            PreviewTool {id:fullToggle;Layout.rightMargin:viewer.inset;kind:"full";enabled:!!app.current;onClicked:app.peek=!app.peek}
        }
        Rectangle {
            id:probeBar;y:heading.height;width:parent.width;visible:height>0;height:viewer.probe&&!app.peek?26:0
            color:"#141414"
            layer.enabled:bridge.hdr
            layer.effect:DisplayLayer {white:bridge.sdrWhite}
            Row {
                anchors.centerIn:parent
                readonly property real unit:Math.min(85,parent.width/(viewer.reading.length+.35))
                Repeater {
                    model:5
                    delegate:T {
                        required property int index
                        visible:!!text
                        width:parent.unit*(index===3?1.35:1)
                        horizontalAlignment:Text.AlignHCenter
                        text:viewer.reading[index]||""
                        font.pixelSize:13;fontSizeMode:Text.HorizontalFit;minimumPixelSize:9
                        color:["#ff8585","#80e5a2","#82baff","#edf2fa","#c4ccd8"][index]
                    }
                }
            }
        }
        Rectangle {
            id:viewport
            color:"black"
            y:app.peek?0:probeBar.y+probeBar.height
            width:parent.width;height:app.peek?parent.height:Math.max(1,tools.y-y)
            onHeightChanged:if(!app.leaving)Qt.callLater(viewer.clampPan)
            clip:true
            Btn {visible:!app.current;anchors.centerIn:parent;text:app.tr("Add files");onClicked:picker.open();z:1}
            Item {id:canvas;anchors.fill:parent}
            Connections {
                target:app.photo
                function onMappingChanged(){app.updatePreview()}
                function onRatioChanged(){if(!app.leaving)Qt.callLater(viewer.clampPan)}
            }
            MouseArea {
                id:hit
                anchors.fill:parent;hoverEnabled:true
                property bool comparing:false
                onPressAndHold:e=>{if(e.button===Qt.LeftButton&&!drag.active)comparing=true}
                onReleased:comparing=false
                onCanceled:comparing=false
                acceptedButtons:Qt.LeftButton|Qt.RightButton
                drag.onActiveChanged:if(drag.active)magnifier.interrupt()
                drag.target:viewer.zoom>1 && !(pressedButtons&Qt.RightButton)?photo:null
                onPressed:e=>{
                    viewer.forceActiveFocus()
                    if(e.button===Qt.RightButton&&viewer.probe&&!app.peek){
                        const p=viewer.point(e.x,e.y)
                        if(viewer.pin)viewer.pin=null
                        else if(photo.ready&&viewer.inside(p)&&app.details.width)
                            viewer.pin=Qt.point((Math.floor(p.x*app.details.width)+.5)/app.details.width,
                                                (Math.floor(p.y*app.details.height)+.5)/app.details.height)
                    }
                }
                onWheel:e=>{
                    magnifier.wheel(e.angleDelta.y,e.x,e.y)
                }
                onPositionChanged:e=>{
                    if(drag.active)viewer.clampPan()
                    if(viewer.probe&&!app.peek)viewer.cursor=Qt.point(e.x,e.y)
                }
                onExited:viewer.cursor=null
                onDoubleClicked:e=>{if(e.button===Qt.LeftButton)magnifier.toggle(e.x,e.y)}
            }
            Rectangle {
                visible:!!viewer.pin&&viewer.probe&&!app.peek
                width:14;height:14;radius:7;border.color:"white";color:"transparent"
                readonly property vector4d rect:photo.rendered.fbox
                x:widthOffset(true);y:widthOffset(false)
                function widthOffset(horizontal) {
                    let uv=viewer.pin||Qt.point(0,0)
                    return (horizontal ? photo.x+photo.width/2+(rect.x+uv.x*rect.z-.5)*photo.rendered.width*viewer.zoom :
                        photo.y+photo.height/2+(rect.y+uv.y*rect.w-.5)*photo.rendered.height*viewer.zoom)-7
                }
                Rectangle{anchors.centerIn:parent;width:12;height:12;radius:6;border.color:"black";color:"transparent"}
            }
            Item {
                id:scopePanel
                visible:viewer.scopeMode!==0&&!!app.current&&!app.peek
                anchors.right:parent.right;anchors.top:parent.top;anchors.margins:9
                width:Math.max(1,Math.min(parent.width-18,236));height:Math.max(1,Math.min(parent.height-18,140))
                SrgbImage {
                    id:scopePlot
                    readonly property real dpr:Screen.devicePixelRatio
                    readonly property size physicalSize:Qt.size(Math.round(parent.width*dpr),Math.round(parent.height*dpr))
                    // Avoid sampling exactly between two texels at fractional desktop scales.
                    function snap(pos){return Math.round(pos*dpr)/dpr-pos}
                    x:snap(viewer.x+viewport.x+scopePanel.x)
                    y:snap(viewer.y+viewport.y+scopePanel.y)
                    width:physicalSize.width/dpr;height:physicalSize.height/dpr
                    onPhysicalSizeChanged:if(viewer.scopeMode)app.updatePreview()
                    source:viewer.scopeId?"image://tools/scope/"+viewer.scopeId:""
                    cache:false;smoothImage:false;gamma:2.2
                }
                MouseArea {
                    anchors.fill:parent;hoverEnabled:true;acceptedButtons:Qt.RightButton|Qt.LeftButton
                    onEntered:viewer.cursor=null
                    onClicked:e=>{if(e.button===Qt.RightButton)viewer.pin=null;else viewer.scopeMode=3-viewer.scopeMode}
                }
            }
        }
    }
    component Actions:RowLayout {
        id:actions
        Keys.onPressed:e=>app.actionKey(actions,e)
    }
    component Sheet:Popup {
        required property Item initialButton
        onOpened:initialButton.forceActiveFocus(Qt.TabFocusReason)
        parent:Overlay.overlay
        anchors.centerIn:parent;modal:true;padding:18;width:390
        implicitHeight:contentChildren[0]?contentChildren[0].implicitHeight+36:36
        focus:true
        background:Rectangle {color:app.panel;border.color:app.line;radius:8}
    }
    component FrameStyles:ColumnLayout {
        id:styles
        property bool defaults:false
        readonly property var value:defaults?settings.frameDraft:app.draft
        readonly property int selected:defaults?value.style:value.frame
        property var labels:[app.tr("None"),app.tr("Outer"),app.tr("Inset"),app.tr("Bar"),app.tr("Overlay")]
        Layout.fillWidth:true; spacing:10
        function variant(i,d=value){
            const v=i===d.style?d:d.variants?.[i]
            return {bg:v&&app.compatibleBackground(i,v.bg)?v.bg:(i===3?1:0),
                    camera:v?.camera??true,parameters:v?.parameters??true}
        }
        function card(i){
            if(!i)return 0
            let v=variant(i)
            return [0,1,4,6,11][i]+v.bg+12*((v.camera?0:1)+(v.parameters?0:2))
        }
        function change(changes){
            if(defaults){
                const patch=typeof changes==="function"?changes(value):changes
                settings.frameDraft=Object.assign({},value,patch)
                return
            }
            const next=app.setDraft(changes)
            if(next && app.editing<0 && (next.frame || "camera" in changes || "parameters" in changes))
                app.storeFrame(next)
        }
        function choose(i){
            if(!i){change({frame:0});return}
            change(d=>{
                const opts=Object.assign({},d.variants||{})
                opts[d.style]=variant(d.style,d)
                return Object.assign({variants:opts,style:i,frame:defaults?0:i},variant(i,d))
            })
        }
        RowLayout {
            Layout.fillWidth:true;spacing:6
            Repeater {
                model:styles.defaults?4:5
                delegate:Rectangle {
                    id:tile
                    required property int index
                    readonly property int i:index+(styles.defaults?1:0)
                    readonly property int number:styles.card(i)
                    Layout.fillWidth:true;Layout.preferredWidth:100
                    implicitHeight:Math.round((width-10)*7/9)+32
                    radius:3; color:app.base
                    border.width:2;border.color:styles.selected===i?app.blue:cardHover.hovered?app.muted:"transparent"
                    Item {
                        x:5;y:5;width:parent.width-10;height:width*7/9;clip:true
                        SrgbImage {
                            source:bridge.hdr?"image://framecards/"+tile.number:"qrc:/frame/cards.jpg"
                            gamma:bridge.hdr?1:0
                            displayP3:true
                            width:bridge.hdr?parent.width:parent.width*6+12
                            height:bridge.hdr?parent.height:parent.height*8+16
                            x:bridge.hdr?0:-(tile.number%6)*(parent.width+2)-1
                            y:bridge.hdr?0:-Math.floor(tile.number/6)*(parent.height+2)-1
                            mipmap:true
                        }
                    }
                    T {anchors.bottom:parent.bottom;height:26;width:parent.width;horizontalAlignment:Text.AlignHCenter;text:styles.labels[tile.i];font.pixelSize:13}
                    HoverHandler{id:cardHover;cursorShape:Qt.PointingHandCursor}
                    TapHandler{onTapped:styles.choose(tile.i)}
                }
            }
        }
        RowLayout {
            visible:styles.selected>0&&styles.selected!==4
            spacing:10
            T{text:app.tr("Background");Layout.rightMargin:12}
            Repeater {
                model:styles.value.style===3?[1,2,3,4]:[0,1,2]
                delegate:Rectangle {
                    id:swatch
                    required property int modelData
                    width:32;height:32;radius:16;color:"transparent"
                    border.width:2;border.color:modelData===styles.value.bg?app.blue:app.line
                    Rectangle {
                        anchors.centerIn:parent;width:24;height:24;radius:12
                        color:swatch.modelData===1?"white":app.shade("141414")
                        visible:swatch.modelData===1||swatch.modelData===2
                    }
                    SrgbImage {
                        visible:swatch.modelData===0||swatch.modelData>=3
                        white:80
                        anchors.centerIn:parent;width:24;height:24;mipmap:true
                        source:"qrc:/frame/blur.png"
                        sourceClipRect:Qt.rect(Math.max(0,swatch.modelData-2)*128,0,128,128)
                    }
                    HoverHandler{id:swatchHover;cursorShape:Qt.PointingHandCursor}
                    ToolTip.visible:swatchHover.hovered
                    ToolTip.text:app.backgrounds(styles.value.style)[modelData-(styles.value.style===3?1:0)]||""
                    TapHandler{onTapped:styles.change({bg:swatch.modelData})}
                }
            }
        }
        RowLayout {
            visible:styles.defaults;spacing:22
            Check {text:app.tr("Camera");checked:styles.value.camera;onClicked:styles.change({camera:checked})}
            Check {text:app.tr("Parameters");checked:styles.value.parameters;onClicked:styles.change({parameters:checked})}
        }
    }
    Popup {
        id:frame
        parent:frameArrow
        width:Math.min(508,app.width-20);padding:12;margins:5
        x:frameArrow.width-width;y:frameArrow.height+4
        focus:true;modal:true;dim:false
        property bool editingText:false
        onAboutToShow:editingText=false
        background:Rectangle {color:app.panel;border.color:app.line;radius:5}
        ColumnLayout {
            width:parent.width;spacing:8
            RowLayout {
                Title {Layout.fillWidth:true;text:app.tr("Photo Frame")}
                Tool {id:captionToggle;kind:frame.editingText?"left":"pencil";onClicked:frame.editingText=!frame.editingText}
            }
            FrameStyles {id:previewStyles;visible:!frame.editingText}
            GridLayout {
                visible:frame.editingText;columns:3;rowSpacing:8;columnSpacing:12
                Check {id:cameraCheck;text:app.tr("Camera");checked:app.draft.camera;onToggled:previewStyles.change({camera:checked})}
                Field {
                    id:cameraText;Layout.fillWidth:true;implicitHeight:30;verticalAlignment:TextInput.AlignVCenter;topPadding:0;bottomPadding:0
                    enabled:app.draft.camera&&app.images.length===1
                    text:app.images.length===1?app.draft.caption:"";placeholderText:app.tr("Auto")
                    onTextEdited:app.setDraft({caption:text})
                }
                Tool {id:resetCamera;kind:"reset";text:app.tr("Reset");enabled:app.images.length===1;onClicked:app.setDraft({caption:""})}
                Check {id:parametersCheck;text:app.tr("Parameters");checked:app.draft.parameters;onToggled:previewStyles.change({parameters:checked})}
                Field {
                    id:parametersText;Layout.fillWidth:true;implicitHeight:30;verticalAlignment:TextInput.AlignVCenter;topPadding:0;bottomPadding:0
                    enabled:app.draft.parameters&&app.images.length===1
                    text:app.images.length===1?app.draft.params:"";placeholderText:app.tr("Auto")
                    onTextEdited:app.setDraft({params:text})
                }
                Tool {id:resetParameters;kind:"reset";text:app.tr("Reset");enabled:app.images.length===1;onClicked:app.setDraft({params:""})}
            }
        }
    }
    Sheet {
        initialButton:saveSettings
        id:settings;objectName:"settings"
        width:Math.min(app.width-40,580);height:460
        closePolicy:Popup.NoAutoClose
        property string backup
        property int page:0
        property bool saved:false
        property var frameDraft:app.defaultDraft
        property bool working:app.fp32
        property int scopeChoice:app.resolutionMode
        function snapshot(){
            return JSON.stringify([bridge.language,app.appearance,working,scopeChoice,curve.currentIndex,keep.checked,frameDraft])
        }
        function save(){
            saved=true
            const before=JSON.parse(backup)
            if(bridge.language!==before[0])bridge.put("language",bridge.language)
            if(app.appearance!==before[1])bridge.put("appearance",app.appearance)
            app.resolutionMode=scopeChoice;bridge.setWorkingFormat(working)
            bridge.put("resolution",scopeChoice)
            bridge.put("curve",curve.currentIndex);bridge.put("keep",keep.checked)
            app.storeFrame(frameDraft)
            close()
        }
        function resetPreferences(){
            bridge.language=bridge.systemLanguage()
            app.appearance=0
            working=false
            scopeChoice=0
            curve.currentIndex=0
            keep.checked=false
            frameDraft=app.cleanDraft
        }
        function requestClose(quit,update=false){
            if(savePrefs.visible)return
            if(snapshot()===backup){
                close()
                if(quit)Qt.callLater(()=>app.Window.window.close())
                else if(update)Qt.callLater(()=>bridge.updates.accept())
            } else {
                savePrefs.quitAfter=quit
                savePrefs.updateAfter=update
                savePrefs.open()
            }
        }
        onAboutToShow:{
            saved=false
            frameDraft=app.defaultDraft
            scopeChoice=app.resolutionMode
            working=app.fp32
            backup=snapshot()
        }
        onClosed:{
            if(!saved){
                const a=JSON.parse(backup)
                bridge.language=a[0];app.appearance=a[1];curve.currentIndex=a[4];keep.checked=a[5]
            }
            app.refreshInterface()
        }
        ColumnLayout {
            anchors.fill:parent;spacing:12
            focus:true
            Keys.onEscapePressed:settings.requestClose(false)
            RowLayout{
                Title {Layout.fillWidth:true;text:app.tr("Settings")}
                Btn {id:resetSettingsButton;text:app.tr("Reset settings");enabled:!bridge.busy;onClicked:resetPrefs.open()}
                Tool {kind:"close";text:app.tr("Close");onClicked:settings.requestClose(false)}
            }
            RowLayout {
                Repeater{
                    model:[app.tr("General"),app.tr("Processing"),app.tr("Photo Frame"),app.tr("About")]
                    delegate:Btn{required property int index;required property string modelData;Layout.fillWidth:true;Layout.preferredWidth:1;active:index===settings.page;text:modelData;onClicked:settings.page=index}
                }
            }
            Line{}
            GridLayout {
                visible:settings.page===0;columns:2;columnSpacing:14;rowSpacing:10
                T{Layout.preferredWidth:172;text:app.tr("Language")}
                Choice {Layout.fillWidth:true;model:app.languages;currentIndex:bridge.language;onActivated:bridge.language=currentIndex}
                T{Layout.preferredWidth:172;text:app.tr("Appearance")}
                Choice {Layout.fillWidth:true;translateOptions:true;model:app.appearances;currentIndex:app.appearance;onActivated:app.appearance=currentIndex}

            }
            GridLayout {
                visible:settings.page===1;columns:2;columnSpacing:14;rowSpacing:10
                T{Layout.preferredWidth:172;text:app.tr("Working format")}
                Choice {Layout.fillWidth:true;enabled:!bridge.busy&&!app.inputPending;model:app.workingFormats;currentIndex:settings.working?1:0;onActivated:settings.working=!!currentIndex}
                T{Layout.preferredWidth:172;text:app.tr("Scope resolution")}
                Choice {Layout.fillWidth:true;translateOptions:true;model:["Auto","Low","Medium","High"];currentIndex:settings.scopeChoice;onActivated:settings.scopeChoice=currentIndex}
                T {Layout.preferredWidth:172;text:app.tr("SDR base")}
                Choice {id:curve;Layout.fillWidth:true;translateOptions:true;model:["Adaptive","Reinhard"];currentIndex:bridge.get("curve",0)}
                Check {id:keep;Layout.columnSpan:2;text:app.tr("Preserve SDR base");checked:bridge.get("keep",false)}
            }
            FrameStyles {id:settingsFrame; defaults:true;visible:settings.page===2}
            ColumnLayout {
                visible:settings.page===3
                RowLayout {
                    Title{Layout.fillWidth:true;text:"HDR Bridge  "+Qt.application.version}
                    Btn{text:app.tr("Update check");enabled:!bridge.updates.active;onClicked:bridge.updates.check(true)}
                }
                RowLayout {
                    Btn{text:"GitHub";onClicked:Qt.openUrlExternally("https://github.com/RockLithium/hdrbridge")}
                    Btn{text:app.tr("Third-party licenses");onClicked:bridge.licenses()}
                }
            }
            Item{Layout.fillHeight:true}
            Line{}
            Actions {
                Item{Layout.fillWidth:true}
                Btn {Layout.preferredWidth:114;text:app.tr("Cancel");onClicked:settings.close()}
                Btn {id:saveSettings;Layout.preferredWidth:114;text:app.tr("Save");primary:true;onClicked:settings.save()}
            }
        }
    }
    Sheet {
        initialButton:saveChanges
        id:savePrefs;width:444
        property bool quitAfter:false
        property bool updateAfter:false
        function finish(save){
            close()
            if(save)settings.save()
            else settings.close()
            if(quitAfter)Qt.callLater(()=>app.Window.window.close())
            else if(updateAfter)Qt.callLater(()=>bridge.updates.accept())
        }
        ColumnLayout {
            width:parent.width;spacing:14
            Title {Layout.fillWidth:true;text:app.tr("Save changes to settings?")}
            Actions {
                Layout.fillWidth:true;uniformCellSizes:true
                Btn {Layout.fillWidth:true;text:app.tr("Cancel");onClicked:savePrefs.close()}
                Btn {Layout.fillWidth:true;text:app.tr("Discard");onClicked:savePrefs.finish(false)}
                Btn {id:saveChanges;Layout.fillWidth:true;text:app.tr("Save");primary:true;onClicked:savePrefs.finish(true)}
            }
        }
    }
    Sheet{
        initialButton:cancelOutputs
        id:resetOutputs
        ColumnLayout{
            width:parent.width
            Title{text:app.tr("Reset output settings?")}
            T {Layout.fillWidth:true;wrapMode:Text.Wrap;text:app.tr("Restore defaults for all output formats.")}
            T {
                visible:resetOutputs.visible && app.hasFrameEdits()
                Layout.fillWidth:true;wrapMode:Text.Wrap
                text:app.tr("This also clears frame settings and custom text for every photo in the media pool.")
            }
            Actions{
                Layout.alignment:Qt.AlignRight
                Btn{id:cancelOutputs;Layout.preferredWidth:114;text:app.tr("Cancel");onClicked:resetOutputs.close()}
                Btn{id:confirmOutputs;Layout.preferredWidth:114;text:app.tr("Reset");onClicked:{app.resetExportOptions();resetOutputs.close()}}
            }
        }
    }
    Sheet{
        initialButton:cancelReset
        id:resetPrefs
        ColumnLayout{
            width:parent.width
            Title{text:app.tr("Reset settings?")}
            T {Layout.fillWidth:true;wrapMode:Text.Wrap;text:app.tr("Restore defaults for all settings tabs.")}
            Actions{
                Layout.alignment:Qt.AlignRight
                Btn{id:cancelReset;Layout.preferredWidth:114;text:app.tr("Cancel");onClicked:resetPrefs.close()}
                Btn{id:confirmPreferences;Layout.preferredWidth:114;text:app.tr("Reset");onClicked:{settings.resetPreferences();resetPrefs.close()}}
            }
        }
    }
    Sheet {
        initialButton:applyInput
        id:interpret
        width:460
        property var sources:[]
        function begin(){
            const versions=app.syncSources(app.images)
            sources=app.images.map(f=>({path:f.path,preset:app.inputPreset(f),version:versions.get(f.key)}))
            function common(gamut){
                const values=sources.map(f=>bridge.componentFor(f.preset,gamut))
                return values.every(v=>v===values[0])?values[0]:-1
            }
            inputGamut.currentIndex=common(true)
            inputTransfer.currentIndex=common(false)
            match()
        }
        function load(index){
            preset.currentIndex=index>=1000?-1:index
            inputGamut.currentIndex=bridge.componentFor(index,true)
            inputTransfer.currentIndex=bridge.componentFor(index,false)
        }
        function match(){
            const index=mixed?-1:bridge.presetFor(inputGamut.currentIndex,inputTransfer.currentIndex)
            preset.currentIndex=index>=bridge.presets.length?-1:index
        }
        function apply(){
            const changes=[]
            for(const f of sources){
                const g=inputGamut.currentIndex<0?bridge.componentFor(f.preset,true):inputGamut.currentIndex
                const t=inputTransfer.currentIndex<0?bridge.componentFor(f.preset,false):inputTransfer.currentIndex
                const next=bridge.presetFor(g,t)
                if(next!==f.preset)changes.push({path:f.path,preset:next,version:f.version})
            }
            if(!changes.length||bridge.interpret(changes,app.workingFloat))close()
        }
        readonly property bool mixed:inputGamut.currentIndex<0||inputTransfer.currentIndex<0
        onAboutToShow:begin()
        component ColorChoice:Choice {
            Layout.fillWidth:true
            translateOptions:true
            displayText:currentIndex<0?app.tr("Mixed"):label(currentText)
        }
        ColumnLayout {
            width:parent.width;spacing:8
            Title {text:app.tr("Interpret Image")}
            T {
                Layout.fillWidth:true
                text:separate.checked?app.tr("Color gamut and transfer function"):app.tr("Input color space")
            }
            ColorChoice {
                id:preset;visible:!separate.checked;model:bridge.presets
                displayText:currentIndex>=0?label(currentText):interpret.mixed?app.tr("Mixed"):
                            inputGamut.displayText+" / "+inputTransfer.displayText
                onActivated:i=>interpret.load(i)
            }
            RowLayout {
                visible:separate.checked;Layout.fillWidth:true;spacing:8;uniformCellSizes:true
                ColorChoice {id:inputGamut;model:bridge.choices(true);onActivated:interpret.match()}
                ColorChoice {id:inputTransfer;model:bridge.choices(false);onActivated:interpret.match()}
            }
            Check {
                id:separate;Layout.fillWidth:true;text:app.tr("Separate color gamut and transfer function")
                checked:bridge.get("separateInputColor",false)
                onToggled:bridge.put("separateInputColor",checked)
            }
            T {
                Layout.fillWidth:true;color:app.muted;wrapMode:Text.Wrap
                text:app.tr("Images with gain maps and CMYK images will be skipped.")
            }
            Actions {
                Layout.alignment:Qt.AlignRight;uniformCellSizes:true
                Btn {id:applyInput;Layout.preferredWidth:100;text:app.tr("Apply");primary:true;onClicked:interpret.apply()}
                Btn {Layout.preferredWidth:100;text:app.tr("Cancel");onClicked:interpret.close()}
            }
        }
    }
    Sheet {
        initialButton:cancelFiles
        id:confirm
        property var paths:[]
        property var revisions:({})
        readonly property bool clearing:paths.length===0
        function show(files){
            const snapshot={}
            // Never adopt a same-name replacement between browsing and pressing Delete.
            for(const f of files)snapshot[f.path]=f.version||""
            revisions=snapshot
            paths=files.map(f=>f.path)
            open()
        }
        width:Math.min(416,app.width-32)
        Overlay.modal:Rectangle {color:Qt.rgba(0,0,0,0.42)}
        ColumnLayout {
            width:parent.width;spacing:10
            Title {
                Layout.fillWidth:true;wrapMode:Text.Wrap;elide:Text.ElideNone
                text:confirm.clearing?app.tr("Clear media pool?"):app.tr("Move original files to the Recycle Bin?")
            }
            T {
                visible:confirm.clearing;Layout.fillWidth:true;color:app.muted
                wrapMode:Text.Wrap;elide:Text.ElideNone
                text:app.tr("Original files and queued tasks will be kept.")
            }
            T {
                visible:!confirm.clearing&&confirm.paths.length>1;Layout.fillWidth:true;color:app.muted
                text:app.tr("Selected %s").replace("%s",confirm.paths.length)
            }
            Rectangle {
                visible:!confirm.clearing;Layout.fillWidth:true
                implicitHeight:Math.min(4,confirm.paths.length)*44+6
                radius:4;color:app.base;border.color:app.line
                ListView {
                    anchors.fill:parent;anchors.margins:3;clip:true
                    model:confirm.paths;boundsBehavior:Flickable.StopAtBounds
                    ScrollBar.vertical:ScrollBar {}
                    delegate:Column {
                        required property string modelData
                        readonly property int slash:modelData.lastIndexOf("/")
                        width:ListView.view.width;height:44;leftPadding:7;topPadding:3
                        T {width:parent.width-22;height:20;text:parent.modelData.slice(parent.slash+1);elide:Text.ElideMiddle}
                        T {width:parent.width-22;height:18;text:parent.modelData.slice(0,parent.slash+1);elide:Text.ElideMiddle;color:app.muted;font.pixelSize:12}
                        HoverHandler {id:pathHover}
                        ToolTip.visible:pathHover.hovered;ToolTip.delay:500;ToolTip.text:modelData
                    }
                }
            }
            Actions {
                Layout.alignment:Qt.AlignRight;Layout.topMargin:4;spacing:8
                Btn {id:cancelFiles;Layout.preferredWidth:112;text:app.tr("Cancel");onClicked:confirm.close()}
                Btn {
                    id:acceptFiles;Layout.preferredWidth:Math.max(112,implicitWidth)
                    text:confirm.clearing?app.tr("Clear"):app.tr("Move to Recycle Bin")
                    enabled:!bridge.busy&&!app.inputPending&&app.editing<0
                    onClicked:{
                        if(confirm.clearing)app.clearPool()
                        else bridge.transfer(confirm.paths,app.folder,app.pool.map(f=>f.path),true,confirm.revisions)
                        confirm.close()
                    }
                }
            }
        }
    }
}
