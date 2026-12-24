import type { Buzzer } from '../sdk'

// One cycle at the native sample rate. Web Audio resamples for the output device.
export class BuzzerPlayer {
  private context?:AudioContext
  private output?:GainNode
  private volume=1
  private source?:AudioBufferSourceNode
  private restore?:(running:boolean)=>void

  setVolume(percent:number) {
    this.volume=percent/100
    if(this.output)this.output.gain.value=this.volume
  }

  // Creating even a silent gain graph can block the first input event while
  // the audio device starts. Prepare it before the keypad becomes interactive.
  // Leave resume and the subscription to the user's actual input gesture.
  prepare() {
    if(this.context?.state==='closed'){
      this.restore?.(false)
      this.close()
    }
    if(this.context || typeof AudioContext==='undefined')return
    let pending:AudioContext|undefined
    try {
      const ctx=pending=new AudioContext()
      const output=ctx.createGain()
      output.gain.value=this.volume
      output.connect(ctx.destination)
      ctx.onstatechange=()=>this.stateChanged(ctx)
      // Do not retain a partially initialized graph if setup fails.
      this.context=ctx
      this.output=output
    } catch {
      if(pending)this.closeContext(pending)
    }
  }

  private stateChanged(ctx:AudioContext) {
    if(this.context!==ctx)return
    if(ctx.state!=='running')this.silence()
    this.restore?.(ctx.state==='running')
  }

  unlock(resumed:(running:boolean)=>void) {
    try {
      // Some engines may reject preparation before a gesture. Retry here.
      this.prepare()
      const ctx=this.context
      if(!ctx)return
      this.restore=resumed
      if(ctx.state==='running')resumed(true)
      else void ctx.resume().then(()=>this.stateChanged(ctx)).catch(()=>{})
    } catch { /* A blocked audio device must not prevent keyboard input. */ }
  }

  private closeContext(ctx:AudioContext) {
    ctx.onstatechange=null
    try {
      if(ctx.state!=='closed')void ctx.close().catch(()=>{})
    } catch { /* Closing an unavailable audio device is best effort. */ }
  }

  play([rate,period,high,tempo,audible,remaining]:Buzzer) {
    this.silence()
    const ctx=this.context
    if(!ctx || !this.output || ctx.state!=='running' || !audible || !period || (tempo===2 && !remaining))return
    const cycle=ctx.createBuffer(1,period,rate)
    cycle.getChannelData(0).fill(0.5,0,high)
    const source=ctx.createBufferSource()
    source.buffer=cycle
    source.loop=true
    source.connect(this.output)
    source.onended=()=>{
      source.disconnect()
      if(this.source===source)this.source=undefined
    }
    this.source=source
    source.start()
    if(remaining)source.stop(ctx.currentTime+remaining/1000)
  }

  silence() {
    this.source?.stop()
    this.source?.disconnect()
    this.source=undefined
  }

  close() {
    this.restore=undefined
    this.silence()
    const ctx=this.context
    this.context=undefined
    this.output=undefined
    if(ctx)this.closeContext(ctx)
  }
}
