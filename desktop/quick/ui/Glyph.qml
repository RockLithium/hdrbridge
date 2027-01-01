import QtQuick

Item {
    required property color pen
    required property string icon
    Canvas {
        anchors.centerIn:parent;anchors.alignWhenCentered:false
        readonly property real dpr:Screen.devicePixelRatio
        width:Math.round(parent.width*dpr);height:Math.round(parent.height*dpr)
        scale:1/dpr
        onDprChanged:requestPaint()
        readonly property color pen:parent.pen
        readonly property string icon:parent.icon
        onPenChanged:requestPaint()
        onIconChanged:requestPaint()
        onPaint:{
            const c=getContext("2d")
            c.reset();c.translate(width/2,height/2);c.scale(dpr,dpr);c.translate(-10,-10)
            c.strokeStyle=pen;c.fillStyle=pen;c.lineWidth=1.6;c.lineCap="round";c.lineJoin="round"
            function path(p){
                c.beginPath();c.moveTo(p[0],p[1])
                for(let i=2;i<p.length;i+=2)c.lineTo(p[i],p[i+1])
                c.stroke()
            }
            if(icon==="folder")path([2,5,8,5,10,7,18,7,18,16,2,16,2,5])
            else if(icon==="open"){path([3,10,3,4,8,4,10,6,16,6,16,8]);path([2,16,5,9,19,9,16,16,2,16])}
            else if(icon==="copy"){path([5,13,3,13,3,3,13,3,13,5]);c.strokeRect(7,7,10,10)}
            else if(icon==="trash"){
                path([3,5,17,5]);path([7,5,7,2.5,13,2.5,13,5])
                path([5,5,6,17.5,14,17.5,15,5]);path([8.5,8,8.5,14]);path([11.5,8,11.5,14])
            }
            else if(icon==="settings"){
                c.beginPath()
                for(let i=0;i<8;++i){
                    const a=i*Math.PI/4
                    for(const [angle,r] of [[a-.32,6.8],[a-.17,8.7],[a+.17,8.7],[a+.32,6.8]]){
                        c.lineTo(10+r*Math.cos(angle),10+r*Math.sin(angle))
                    }
                }
                c.closePath();c.stroke()
                c.beginPath();c.arc(10,10,3,0,2*Math.PI);c.stroke()
            }
            else if(icon==="minus")path([4,10,16,10])
            else if(icon==="info"){c.beginPath();c.arc(10,10,8,0,2*Math.PI);c.stroke();path([10,9,10,14]);path([10,6,10,6.3])}
            else if(icon==="fit"){
                c.strokeRect(5,7,10,6)
                path([5,3,1,3,1,7]);path([15,3,19,3,19,7])
                path([5,17,1,17,1,13]);path([15,17,19,17,19,13])
            }
            else if(icon==="actual"){
                c.beginPath();c.arc(8,8,6.5,0,2*Math.PI);c.stroke()
                c.strokeRect(5.5,5.5,5,5);path([13,13,18,18])
            }
            else if(icon==="scope"){c.lineWidth=2;path([4,16,4,10]);path([10,16,10,3]);path([16,16,16,7])}
            else if(icon==="probe"){path([4,14,12,6,15,9,7,17,3,18,4,14]);path([10,4,17,11]);path([12,6,16,2,19,5,15,9])}
            else if(icon==="reset"){c.beginPath();c.arc(10,10,7,3.95,8.78);c.stroke();path([4,2,4,6,8,6])}
            else if(icon==="full"){for(let i=0;i<4;++i){path([3,8,3,3,8,3]);c.translate(20,0);c.rotate(Math.PI/2)}}
            else if(icon==="exitFull"){for(let i=0;i<4;++i){path([3,8,8,8,8,3]);c.translate(20,0);c.rotate(Math.PI/2)}}
            else if(icon==="close"){path([5,5,15,15]);path([5,15,15,5])}
            else if(icon==="pencil"){path([3,13,13,3,17,7,7,17,2,18,3,13]);path([11,5,15,9])}
            else if(icon==="eye"){path([2,10,5,7,8,6,12,6,15,7,18,10,15,13,12,14,8,14,5,13,2,10]);c.beginPath();c.arc(10,10,2.4,0,6.29);c.fill()}
        else if(icon==="plus"){path([4,10,16,10]);path([10,4,10,16])}
        else if(icon==="parent"){path([4,10,10,4,16,10]);path([10,4,10,16])}
        else if(icon==="left")path([12,5,7,10,12,15])
            else if(icon==="right")path([8,5,13,10,8,15])
            else if(icon==="down")path([5,8,10,13,15,8])
            else if(icon==="up")path([5,12,10,7,15,12])
        }
    }
}
