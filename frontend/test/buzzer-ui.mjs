import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {decode} from '@msgpack/msgpack'
import {base,connect,models,until} from './debug-client.mjs'
const {chromium}=createRequire(import.meta.url)('playwright')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
async function check(m){
  assert.equal(m.state,'off')
  const url=base+'/api/instances/'+m.id
  const ctx=await browser.newContext()
  const page=await ctx.newPage()
  const errors=[],tones=[],subscriptions=[]
  page.setDefaultTimeout(5000)
  page.on('pageerror',e=>errors.push(e.message))
  page.on('websocket',ws=>{
    ws.on('framereceived',({payload})=>{
      const msg=decode(payload)
      if(msg[0]==='update'&&msg[5]?.[0]===44100)tones.push(msg[5])
    })
    ws.on('framesent',({payload})=>{
      const msg=decode(payload)
      if(msg[0]==='subscribe'&&msg[4]==='buzzer')subscriptions.push(msg)
    })
  })
  // Probe actual audio samples in the graph without changing the output device.
  await ctx.addInitScript(()=>{
    window.WebSocket=class extends WebSocket {
      constructor(...args){super(...args);window.testSocket=this}
    }
    window.audioGraphs=0
    const connect=AudioNode.prototype.connect
    AudioNode.prototype.connect=function(...args){
      if(this instanceof GainNode && args[0]===this.context.destination){
        window.audioGraphs++
        const meter=window.meter=this.context.createAnalyser()
        connect.call(this,meter)
        connect.call(meter,args[0])
        return args[0]
      }
      return connect.apply(this,args)
    }
    window.sound=()=>{
      if(!window.meter||window.meter.context.state!=='running')return false
      const samples=new Float32Array(meter.fftSize)
      meter.getFloatTimeDomainData(samples)
      return samples.some(x=>Math.abs(x)>0.1)
    }
  })
  assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:m.id})).status,204)
  const a=connect(m.id)
  async function tool(...args){
    const r=await a.debug('tool',...args)
    assert.equal(r.error,'')
    return r.data
  }
  const write=(addr,value)=>tool('poke','All',addr,value)
  const saved=new Map()
  try{
    await until(()=>a.frame)
    a.send('pause',true)
    await until(()=>a.frame[2])
    await page.goto(base+'/emu/?id='+m.id)
    await page.locator('.key').first().waitFor({state:'attached'})
    const debug=await ctx.newPage()
    await debug.goto(base+'/debugger/?id='+m.id)
    await debug.locator('#tab-watch').click()
    for(const addr of [0xf028,0xf2c0,0xf2c1,0xf2c2,0xf2c3])
      saved.set(addr,(await tool('memory','All',addr,1)).data[0])
    await write(0xf028,saved.get(0xf028)&~16)
    await write(0xf2c0,0)
    await write(0xf2c1,3)
    await write(0xf2c2,1)
    await write(0xf2c3,8)
    await write(0xf2c0,1)
    await page.waitForFunction(()=>window.audioGraphs===1)
    assert.equal(await page.evaluate(()=>window.sound()),false)
    assert.equal(subscriptions.length,0,'no buzzer subscription before user activation')
    await page.evaluate(()=>window.dispatchEvent(new KeyboardEvent('keydown',{key:'Shift'})))
    await page.waitForTimeout(100)
    assert.equal(subscriptions.length,0,'synthetic input does not unlock audio')
    assert.equal(await page.evaluate(()=>window.sound()),false)
    await page.bringToFront()
    await page.keyboard.press('Shift')
    await page.waitForFunction(()=>window.sound())
    assert.equal(subscriptions.length,1)
    assert.deepEqual(tones.at(-1),[44100,215,107,3,true,0])
    await page.evaluate(()=>window.meter.context.suspend())
    await page.waitForFunction(()=>!window.sound())
    await page.keyboard.press('Shift')
    await page.waitForFunction(()=>window.sound())
    assert.equal(await page.evaluate(()=>window.audioGraphs),1,'resume the prepared graph')
    assert.equal(await debug.evaluate(()=>!!window.meter),false)
    const launcher=await ctx.newPage()
    await launcher.route('**/api/startup',route=>route.fulfill({status:204}))
    await launcher.goto(base+'/')
    await launcher.locator('nav button').last().click()
    const volume=launcher.locator('.settings input[type=range]')
    await volume.press('Home')
    await page.waitForFunction(()=>!window.sound())
    await volume.press('End')
    await page.waitForFunction(()=>window.sound())
    await launcher.close()
    await page.bringToFront()
    await write(0xf2c2,7)
    await until(()=>tones.at(-1)?.[1]===861)
    assert.equal(tones.at(-1)[2],430)
    await write(0xf2c0,0)
    await page.waitForFunction(()=>!window.sound())
    await write(0xf2c1,2)
    await write(0xf2c0,1)
    await page.waitForFunction(()=>window.sound())
    assert.ok(tones.at(-1)[5]>0&&tones.at(-1)[5]<=313)
    await page.waitForFunction(()=>!window.sound())
    await until(()=>tones.at(-1)[1]===0)
    await write(0xf2c1,0)
    await write(0xf2c0,1)
    const n=tones.length
    await until(()=>tones.length>=n+3)
    assert.ok(tones.slice(n).some(t=>t[4])&&tones.slice(n).some(t=>!t[4]))
    await write(0xf2c1,3)
    await page.waitForFunction(()=>window.sound())
    await ctx.setOffline(true)
    await page.waitForFunction(()=>!window.sound())
    await ctx.setOffline(false)
    await page.waitForFunction(()=>window.sound())
    await page.evaluate(()=>window.testSocket.close())
    await page.waitForFunction(()=>!window.sound())
    await page.waitForFunction(()=>window.sound())
    assert.equal(await page.evaluate(()=>window.audioGraphs),1,'reconnect reuses the prepared graph')
    await write(0xf028,saved.get(0xf028)|16)
    await page.waitForFunction(()=>!window.sound())
    await write(0xf028,saved.get(0xf028)&~16)
    await write(0xf2c0,1)
    await page.waitForFunction(()=>window.sound())
    a.send('reset')
    await page.waitForFunction(()=>!window.sound())
    await write(0xf028,saved.get(0xf028)&~16)
    await write(0xf2c1,3)
    await write(0xf2c2,1)
    await write(0xf2c3,8)
    await write(0xf2c0,1)
    await page.waitForFunction(()=>window.sound())
    // Navigate away without destroying the document: Device must close its
    // playing graph and release the subscription on normal component teardown.
    await page.evaluate(()=>location.hash='?')
    await page.waitForFunction(()=>window.meter.context.state==='closed')
    assert.equal(await page.evaluate(()=>window.sound()),false)
    assert.deepEqual(errors,[])
    console.log('PASS Web Audio',m.folder)
  }finally{
    await ctx.close()
    try{for(const [addr,value] of [...saved].reverse())await write(addr,value)}
    finally{a.ws.close();await fetch(url,{method:'DELETE'})}
  }
}
try{
  for(const hw of [5,4])await check(models.find(m=>m.state==='off'&&m.hardware===hw))
}finally{await browser.close()}
