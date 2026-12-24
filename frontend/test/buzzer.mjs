import assert from 'node:assert/strict'
import test from 'node:test'
import {setImmediate as tick} from 'node:timers/promises'
import {BuzzerPlayer} from '../packages/renderer/buzzer.ts'

function mockAudio(t) {
  const contexts=[]
  const options={state:'suspended',fail:''}
  class Context {
    constructor(){
      if(options.fail==='constructor')throw Error('Needs gesture')
      this.state=options.state
      this.destination={}
      this.resumes=[]
      this.closed=0
      this.gains=0
      this.sources=[]
      contexts.push(this)
    }
    createGain(){
      if(options.fail==='gain')throw Error('Audio unavailable')
      this.gains++
      const gain=this.output={gain:{value:1},connect:dest=>{
        if(options.fail==='connect')throw Error('Audio unavailable')
        assert.equal(dest,this.destination)
        gain.connected=true
      }}
      return gain
    }
    createBuffer(channels,size){
      const samples=new Float32Array(size)
      return {getChannelData:()=>samples}
    }
    createBufferSource(){
      const source={connect:dest=>assert.equal(dest,this.output),start:()=>source.started=true,
        stop:()=>source.stopped=true,disconnect:()=>source.disconnected=true}
      this.sources.push(source)
      return source
    }
    resume(){return new Promise((resolve,reject)=>this.resumes.push({resolve,reject}))}
    change(state){this.state=state;this.onstatechange?.()}
    close(){this.closed++;this.state='closed';return Promise.resolve()}
  }
  const previous=globalThis.AudioContext
  globalThis.AudioContext=Context
  t.after(()=>{
    if(previous===undefined)delete globalThis.AudioContext
    else globalThis.AudioContext=previous
  })
  return {contexts,options}
}

test('prepares one silent graph before input, resumes on input and tracks state',async t=>{
  const {contexts}=mockAudio(t)
  const player=new BuzzerPlayer(), ready=[]
  player.setVolume(35)
  player.prepare()
  player.prepare()
  const [ctx]=contexts
  assert.equal(contexts.length,1)
  assert.equal(ctx.gains,1)
  assert.equal(ctx.output.connected,true)
  assert.equal(ctx.output.gain.value,.35)
  assert.equal(ctx.resumes.length,0)
  assert.equal(ctx.sources.length,0)
  player.setVolume(80)
  assert.equal(ctx.output.gain.value,.8)
  player.unlock(running=>ready.push(running))
  assert.equal(ctx.resumes.length,1)
  assert.deepEqual(ready,[])
  ctx.state='running'
  ctx.resumes[0].resolve()
  await tick()
  assert.deepEqual(ready,[true])
  player.play([44100,215,107,3,true,0])
  const [source]=ctx.sources
  assert.equal(source.started,true)
  ctx.change('suspended')
  assert.equal(ready.at(-1),false)
  assert.ok(source.stopped&&source.disconnected)
  // A refused resume must not prevent another real input gesture from retrying.
  player.unlock(running=>ready.push(running))
  ctx.resumes[1].reject(Error('Needs activation'))
  await tick()
  assert.equal(ready.at(-1),false)
  player.unlock(running=>ready.push(running))
  ctx.change('running')
  ctx.resumes[2].resolve()
  await tick()
  assert.equal(ready.at(-1),true)
  assert.equal(contexts.length,1)
  player.close()
  assert.equal(ctx.closed,1)
  assert.equal(ctx.onstatechange,null)
})

test('a running prepared context does not start sound or subscriptions before a gesture',t=>{
  const {contexts,options}=mockAudio(t)
  options.state='running'
  const player=new BuzzerPlayer(), ready=[]
  player.prepare()
  const [ctx]=contexts
  assert.equal(ctx.sources.length,0)
  assert.equal(ctx.resumes.length,0)
  ctx.change('suspended')
  ctx.change('running')
  player.unlock(running=>ready.push(running))
  assert.deepEqual(ready,[true])
  assert.equal(ctx.resumes.length,0)
  player.close()
})

test('unavailable audio and partial graph setup are safe and retryable at unlock',t=>{
  const {contexts,options}=mockAudio(t)
  const player=new BuzzerPlayer(), ready=[]
  for(const stage of ['constructor','gain','connect']){
    options.fail=stage
    assert.doesNotThrow(()=>player.prepare())
  }
  assert.equal(contexts.length,2)
  assert.ok(contexts.every(ctx=>ctx.closed===1))
  options.fail=''
  options.state='running'
  player.unlock(running=>ready.push(running))
  assert.equal(contexts.length,3)
  assert.equal(contexts.at(-1).output.connected,true)
  assert.deepEqual(ready,[true])
  player.close()
})

test('closed or replaced contexts cannot restore a subscription after teardown',async t=>{
  const {contexts}=mockAudio(t)
  const player=new BuzzerPlayer(), ready=[]
  player.prepare()
  const [old]=contexts
  player.unlock(running=>ready.push(running))
  const stale=old.onstatechange
  old.state='closed' // The browser has not dispatched statechange yet.
  player.prepare()
  const next=contexts.at(-1)
  assert.notEqual(old,next)
  assert.deepEqual(ready,[false])
  old.state='running'
  stale()
  old.resumes[0].resolve()
  await tick()
  assert.deepEqual(ready,[false])
  player.unlock(running=>ready.push(running))
  assert.equal(next.resumes.length,1)
  const abandoned=next.onstatechange
  player.close()
  next.state='running'
  abandoned()
  next.resumes[0].resolve()
  await tick()
  assert.deepEqual(ready,[false])
  assert.equal(next.closed,1)
})

test('a browser without Web Audio can still accept input',t=>{
  mockAudio(t)
  delete globalThis.AudioContext
  const player=new BuzzerPlayer()
  assert.doesNotThrow(()=>player.prepare())
  player.unlock(()=>assert.fail('no audio device resumed'))
  assert.doesNotThrow(()=>player.close())
})
