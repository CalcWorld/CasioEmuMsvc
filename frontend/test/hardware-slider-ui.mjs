// Real Vue app and native worker, using disposable fixtures from the smoke
// harness. Only obsolete subscription delivery is deliberately fault-injected.
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {decode} from '@msgpack/msgpack'
import {setTimeout as delay} from 'node:timers/promises'
const {chromium}=createRequire(import.meta.url)('playwright')
const base=process.env.EMU_URL
assert.equal(new URL(base).hostname,'127.0.0.1','use an isolated native service')
const {models}=await (await fetch(base+'/api/local/models')).json()
const model=models.find(m=>m.folder==='fixture-browser')??models.find(m=>m.folder==='fixture-cwii')
assert.ok(model,'use synthetic CWII fixture')
assert.equal(model.state,'off')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
async function until(check,label,ms=7000){
  const deadline=Date.now()+ms
  while(Date.now()<deadline){if(await check())return;await delay(20)}
  assert.fail(label)
}
async function initContext(mobile=false,locale='zh-CN'){
  const ctx=await browser.newContext({locale,hasTouch:mobile,isMobile:mobile,viewport:{width:mobile?375:1366,height:850}})
  await ctx.route('**/*',route=>{
    if(new URL(route.request().url()).origin!==new URL(base).origin)return route.abort()
    if(route.request().url().endsWith('/api/startup/update'))return route.fulfill({status:204})
    return route.continue()
  })
  await ctx.addInitScript(()=>{
    const d=new Date(),date=[d.getFullYear(),d.getMonth()+1,d.getDate()].map(n=>String(n).padStart(2,'0')).join('-')
    localStorage.setItem('casioemu.startup.license.day',date)
  })
  return ctx
}
async function tabs(){
  const ctx=await initContext()
  try{
    const p=await ctx.newPage()
    // Enable the optional online tab using the real local catalog response,
    // without making any external provider request.
    await p.route('**/api/local/models',async route=>{
      const response=await route.fetch()
      return route.fulfill({json:{...await response.json(),onlineModels:true}})
    })
    await p.goto(base)
    const nav=p.locator('.heading nav')
    await nav.getByText('系统设置',{exact:true}).waitFor()
    for(const width of [320,375,1366]){
      await p.setViewportSize({width,height:850})
      assert.ok(await nav.locator('button').evaluateAll(items=>items.length===5&&items.every(b=>
        Math.abs(b.getBoundingClientRect().top-items[0].getBoundingClientRect().top)<1 &&
        getComputedStyle(b).whiteSpace==='nowrap' && getComputedStyle(b).flexShrink==='0'
      )), 'all five Chinese tabs occupy a single row at '+width)
    }
    await p.setViewportSize({width:320,height:850})
    await nav.getByText('系统设置',{exact:true}).click()
    await p.locator('section.settings').waitFor()
  }finally{await ctx.close()}
}
async function sliders(mobile){
  const ctx=await initContext(mobile,mobile?'zh-CN':'en-US')
  const turn=await fetch(base+'/api/local/launch',{method:'POST',body:model.id})
  assert.equal(turn.status,204)
  try{
    const p=await ctx.newPage()
    let commands=0,subscriptions=0,stale=0,acks=0,fresh=0,latest
    p.on('pageerror',e=>{throw e})
    await p.routeWebSocket(/\/ws\?id=/,route=>{
      const server=route.connectToServer()
      let slot,gen,last,ackId,holdUntil=0
      route.onMessage(bytes=>{
        const msg=decode(bytes)
        if(msg[0]==='subscribe'&&msg[4]==='hardware'){slot=msg[1];gen=msg[2];subscriptions++}
        if(msg[0]==='debug'&&msg[3]==='configure'){commands++;ackId=msg[1]}
        server.send(bytes)
      })
      server.onMessage(bytes=>{
        const msg=decode(bytes)
        if(msg[0]==='debug'&&msg[1]===ackId&&!msg[2]){
          route.send(bytes);acks++
          assert.ok(last,'previous real hardware stream snapshot')
          route.send(last);stale++;holdUntil=Date.now()+300
        } else if(msg[0]==='update'&&msg[1]===slot&&msg[2]===gen){
          last=Buffer.from(bytes);latest=msg[5]
          const wait=holdUntil-Date.now()
          if(wait>0)setTimeout(()=>{route.send(bytes);fresh++},wait)
          else{route.send(bytes);fresh++}
        } else route.send(bytes)
      })
    })
    await p.goto(base+'/debugger/?id='+model.id)
    await p.locator('#tab-hardware').click()
    const panel=p.locator('#panel-hardware')
    const sliders=panel.locator('input[type=range]')
    await sliders.nth(3).waitFor()
    const cdp=mobile?await ctx.newCDPSession(p):undefined
    for(let n=0;n<4;n++){
      const slider=sliders.nth(n)
      const output=panel.locator('output').nth(n)
      await slider.scrollIntoViewIfNeeded()
      const beforeCommands=commands,beforeAcks=acks,beforeFresh=fresh
      const box=await slider.boundingBox();assert.ok(box)
      const from={x:box.x+box.width*.25,y:box.y+box.height/2}
      const to={x:box.x+box.width*(n===0?.72:.89),y:from.y}
      if(cdp){
        await cdp.send('Input.dispatchTouchEvent',{type:'touchStart',touchPoints:[from]})
        await cdp.send('Input.dispatchTouchEvent',{type:'touchMove',touchPoints:[to]})
      }else{
        await p.mouse.move(from.x,from.y);await p.mouse.down()
        await p.mouse.move(to.x,to.y,{steps:4})
      }
      const value=Number(await slider.inputValue())
      const text=n===0?(2**value/1048576).toFixed(6)+' MHz':n===2?(value/100).toFixed(2):String(value)
      await until(async()=>await output.innerText()===text,'slider label must follow actual dragged thumb')
      // Even a delayed subscription sample cannot reset the press in progress.
      await delay(120)
      assert.equal(commands,beforeCommands)
      assert.equal(await output.innerText(),text)
      if(cdp)await cdp.send('Input.dispatchTouchEvent',{type:'touchEnd',touchPoints:[]})
      else await p.mouse.up()
      await until(()=>acks===beforeAcks+1,'one acknowledged configuration on release')
      await delay(90)
      assert.equal(await output.innerText(),text,'stale pre-ACK sample does not flash old value')
      await until(()=>fresh>beforeFresh && subscriptions>=n+2,'fresh native hardware generation')
      const expected=[latest.cps===2**value,latest.threshold===value,Math.round(latest.brightness*100)===value,latest.buffer===value][n]
      assert.ok(expected,'real hardware state matches '+n)
      assert.equal(await output.innerText(),text)
      assert.equal(commands,beforeCommands+1)
    }
    assert.equal(commands,4)
    assert.equal(stale,4)
    const factory=panel.getByRole('checkbox',{name:mobile?'工厂测试模式':'Factory test mode'})
    for(const enabled of [true,false]){
      await factory.setChecked(enabled)
      await until(()=>latest.factory_test===enabled,'factory test worker state')
      await until(async()=>await factory.isChecked()===enabled,'factory test checkbox')
    }
    console.log('PASS',mobile?'touch':'mouse','four realtime slider labels, one command on release, stale sample rejected, actual native hardware values')
  }finally{
    await ctx.close()
    const stop=await fetch(base+'/api/instances/'+model.id,{method:'DELETE'})
    assert.equal(stop.status,204)
  }
}
try{
  await tabs()
  console.log('PASS Chinese five-tab single row at 320/375/1366 including scrollable Settings')
  await sliders(false)
  await sliders(true)
}finally{await browser.close()}
