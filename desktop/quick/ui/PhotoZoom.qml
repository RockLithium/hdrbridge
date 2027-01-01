pragma ComponentBehavior: Bound
import QtQuick

// Scale is expressed in physical display pixels per source pixel. Zero means Fit.
Item {
    id: view
    required property HdrImage image
    required property int sourceWidth
    readonly property real fitScale: image.rendered.width*image.rendered.fbox.z*Screen.devicePixelRatio/Math.max(1,sourceWidth)||1
    property real nativeScale:0
    readonly property real zoom:nativeScale>0?nativeScale/fitScale:1
    readonly property bool available:image.ready && sourceWidth>0
    readonly property real target:destination>=0?destination:nativeScale
    property real destination:-1
    property real startScale:1
    property point startOffset
    property point anchor
    property real progress:0
    function clampPan(){
        if(!enabled||!available)return
        const dx=Math.max(0,(image.rendered.width*zoom-image.width)/2)
        const dy=Math.max(0,(image.rendered.height*zoom-image.height)/2)
        image.x=Math.max(-dx,Math.min(dx,image.x))
        image.y=Math.max(-dy,Math.min(dy,image.y))
    }
    function interrupt(){
        motion.stop()
        destination=-1
    }
    function reset(){
        interrupt()
        nativeScale=0
        image.x=0
        image.y=0
    }
    function place(s){
        const factor=s/startScale
        nativeScale=s
        image.x=anchor.x+(startOffset.x-anchor.x)*factor
        image.y=anchor.y+(startOffset.y-anchor.y)*factor
        clampPan()
    }
    function setZoom(s,x=image.width/2,y=image.height/2,duration=0){
        if(!available)return
        interrupt()
        const end=s===0?0:Math.max(Math.min(.01,fitScale),Math.min(Math.max(16,fitScale),s))
        startScale=nativeScale||fitScale
        startOffset=Qt.point(image.x,image.y)
        anchor=Qt.point(x-image.width/2,y-image.height/2)
        if(!duration || Math.abs((end||fitScale)-startScale)<1e-9){
            if(end)place(end)
            else reset()
            return
        }
        progress=0
        destination=end
        motion.duration=duration
        motion.start()
    }
    function wheel(delta,x,y){
        if(!delta)return
        // Accumulate on the previous target even if another notch arrives before the first frame.
        setZoom((target||fitScale)*Math.pow(1.2,delta/120),x,y,115)
    }
    function toggle(x,y){setZoom(target?0:1,x,y,200)}
    onProgressChanged:{
        if(destination<0)return
        const end=destination||fitScale
        place(startScale*Math.pow(end/startScale,progress))
    }
    NumberAnimation {
        id:motion;target:view;property:"progress";from:0;to:1
        easing.type:Easing.OutCubic
        onFinished:{
            if(view.destination===0)view.reset()
            else if(view.destination>0){view.place(view.destination);view.destination=-1}
        }
    }
    onAvailableChanged:if(available&&enabled)Qt.callLater(clampPan)
    onFitScaleChanged:if(enabled)Qt.callLater(clampPan)
    Connections {
        target:view.image;enabled:view.enabled
        function onWidthChanged(){Qt.callLater(view.clampPan)}
        function onHeightChanged(){Qt.callLater(view.clampPan)}
    }
}
