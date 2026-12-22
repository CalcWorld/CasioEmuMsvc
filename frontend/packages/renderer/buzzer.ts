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

  unlock(resumed:(running:boolean)=>void) {
    if(typeof AudioContext==='undefined')return
    try {
      if(!this.context){
        const ctx=this.context=new AudioContext()
        this.output=ctx.createGain()
        this.output.gain.value=this.volume
        this.output.connect(ctx.destination)
        ctx.onstatechange=()=>{
          if(ctx.state!=='running')this.silence()
          this.restore?.(ctx.state==='running')
        }
      }
      this.restore=resumed
      if(this.context.state==='running')resumed(true)
      else void this.context.resume().catch(()=>{})
    } catch { /* A blocked audio device must not prevent keyboard input. */ }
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
    if(this.context){
      this.context.onstatechange=null
      void this.context.close().catch(()=>{})
      this.output=undefined
      this.context=undefined
    }
  }
}
