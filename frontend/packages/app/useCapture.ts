import {onBeforeUnmount,ref,shallowRef,watchEffect,type InjectionKey,type Ref} from 'vue'
import {download,prepareDisplay} from '../renderer/capture'
import type {Frame,Model} from '../sdk'

export const captureKey:InjectionKey<ReturnType<typeof useCapture>>=Symbol()

// One recorder per window, shared by keyboard shortcuts and the hardware tab.
export function useCapture(model:Ref<Model|undefined>,frame:Ref<Frame|undefined>,id:string){
  const scale=ref(3),color=ref('#d6e3d6'),error=ref('')
  const draw=shallowRef<Awaited<ReturnType<typeof prepareDisplay>>>()
  let pending:ReturnType<typeof prepareDisplay>|undefined
  let canvas:HTMLCanvasElement|undefined
  let disposed=false,busy=false
  async function prepare(){
    if(!model.value || draw.value)return
    try{
      pending??=prepareDisplay(model.value,id)
      draw.value=await pending
    }catch{
      error.value='Web.CaptureFailed'
    }finally{pending=undefined}
  }
  async function capture(video:boolean){
    if(busy || !model.value || !frame.value)return
    busy=true
    error.value=''
    try{
      if(!draw.value)await prepare()
      if(!draw.value || disposed)return
      canvas??=document.createElement('canvas')
      draw.value(canvas,frame.value,scale.value,color.value)
      if(video)record(canvas,model.value.name)
      else screenshot(canvas,model.value.name)
    }catch{error.value='Web.CaptureFailed'}
    finally{busy=false}
  }
  const recording=ref(false),count=ref(0)
  const stopping=ref(false)
  let recorder:MediaRecorder|undefined,frameTimer=0,stopTimer=0,encoded=0
  function screenshot(canvas:HTMLCanvasElement,name:string){
    canvas.toBlob(blob=>{
      if(blob)void download(blob,name+'-'+Date.now()+'.png').catch(()=>error.value='Web.CaptureFailed')
      else error.value='Web.CaptureFailed'
    })
  }
  function record(c:HTMLCanvasElement,name:string){
    if(recorder){
      if(stopping.value||recorder.state==='inactive')return
      stopping.value=true
      // A cold encoder may still have no output. Repeat the last submitted frame
      // until the first media chunk arrives, with a bound for a stalled encoder.
      if(encoded>1)recorder.stop()
      else stopTimer=window.setTimeout(()=>{if(recorder?.state==='recording')recorder.stop()},2500)
      return
    }
    let stream:MediaStream|undefined
    try{
      const manual=typeof CanvasCaptureMediaStreamTrack!=='undefined' && 'requestFrame' in CanvasCaptureMediaStreamTrack.prototype
      const buffer=document.createElement('canvas')
      buffer.width=c.width
      buffer.height=c.height
      const ctx=buffer.getContext('2d')!
      ctx.drawImage(c,0,0)
      stream=buffer.captureStream(manual?0:30)
      const track=stream.getVideoTracks()[0] as CanvasCaptureMediaStreamTrack
      const r=recorder=new MediaRecorder(stream)
      const parts:Blob[]=[]
      encoded=0
      r.ondataavailable=e=>{
        if(!e.data.size)return
        parts.push(e.data)
        encoded+=e.data.size
        if(stopping.value&&encoded>1&&r.state==='recording')r.stop()
      }
      r.onerror=()=>error.value='Web.CaptureFailed'
      r.onstop=()=>{
        clearInterval(frameTimer)
        clearTimeout(stopTimer)
        stopping.value=false
        stream?.getTracks().forEach(track=>track.stop())
        recording.value=false
        recorder=undefined
        if(encoded>1)void download(new Blob(parts,{type:r.mimeType}),name+'-'+Date.now()+(r.mimeType.includes('mp4')?'.mp4':'.webm')).catch(()=>error.value='Web.CaptureFailed')
        else error.value='Web.CaptureFailed'
      }
      r.start(250)
      recording.value=true
      count.value=0
      // Continue to submit the still LCD when the native frame is unchanged.
      frameTimer=window.setInterval(()=>{
        if(r.state!=='recording')return
        ctx.drawImage(stopping.value?buffer:c,0,0)
        if(manual)track.requestFrame()
        if(!stopping.value)count.value++
      },1000/30)
    }catch{
      stream?.getTracks().forEach(track=>track.stop())
      recorder=undefined
      error.value='Web.CaptureFailed'
    }
  }
  watchEffect(()=>{
    if(recording.value && !stopping.value && frame.value && canvas)
      draw.value?.(canvas,frame.value,scale.value,color.value)
  })
  function close(){
    clearTimeout(stopTimer)
    if(recorder?.state==='recording')recorder.stop()
  }
  window.addEventListener('pagehide',close)
  onBeforeUnmount(()=>{
    disposed=true
    close()
    window.removeEventListener('pagehide',close)
  })
  return {recording,stopping,count,scale,color,draw,prepare,capture,error}
}
