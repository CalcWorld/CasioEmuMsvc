import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {decode} from '@msgpack/msgpack'
import {base,models} from './debug-client.mjs'
assert.ok(process.env.EMU_URL,'Set EMU_URL to a disposable service')
const {chromium}=createRequire(import.meta.url)('playwright')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
const page=await browser.newPage({viewport:{width:1100,height:800}})
page.setDefaultTimeout(4000)
const el=q=>page.locator(q)
const box=()=>el('aside.debug').boundingBox()
const writes=[],opened=[]
page.on('websocket',ws=>ws.on('framesent',({payload})=>{
  const msg=decode(payload)
  if(msg[3]==='poke')writes.push(msg)
}))
async function show(folder){
  const model=models.find(m=>m.folder===folder)
  assert.equal(model?.state,'off')
  const url=base+'/api/instances/'+model.id
  assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:model.id})).status,204)
  opened.push(url)
  await page.goto(base+'/emu/?id='+model.id)
  await el('.key').first().waitFor({state:'attached'})
  assert.equal(await el('.key').first().evaluate(k=>getComputedStyle(k).cursor),'default')
  await page.keyboard.press('Shift+F10')
  assert.equal(await el('.menu > :first-child').getAttribute('href'),'/')
  assert.equal(await el('.menu > button').count(),3)
  await el('.menu button').nth(1).click()
  await el('#tab-hardware').waitFor()
  return el('[role=tab]').evaluateAll(items=>items.map(t=>t.id.slice(4)))
}
async function drag(selector,dx,dy){
  const r=await el(selector).boundingBox()
  const x=r.x+r.width/2,y=r.y+r.height/2
  await page.mouse.move(x,y)
  await page.mouse.down()
  await page.mouse.move(x+dx,y+dy,{steps:8})
  await page.mouse.up()
}
try{
  const tabs=await show('fx-5800p')
  assert.deepEqual(tabs,'files hardware labels watch calls code rop points locks ropCompiler snapshots qr bitmap Rom Ram PRam Flash All instance'.split(' '))
  await drag('.debug-bar strong',-140,70)
  await drag('.grip',70,50)
  const saved=await box()
  assert.equal(saved.width,434)
  assert.equal(saved.y,82)
  await el('.debug-bar button').nth(1).click()
  await drag('.splitter',-120,0)
  assert.equal((await box()).width,450)
  await page.setViewportSize({width:400,height:800})
  await drag('.splitter',0,-100)
  assert.equal((await box()).height,436)
  const ti=await show('ti30xb-svg')
  assert.deepEqual(ti,'hardware watch calls code points snapshots Registers WRAM DRAM Rom instance'.split(' '))
  assert.equal((await box()).height,436)
  await page.setViewportSize({width:1100,height:800})
  assert.equal((await box()).width,450)
  await el('.debug-bar button').first().click()
  assert.deepEqual(await box(),saved)
  const eps=await show('ELW550TG')
  assert.ok(!eps.includes('rop') && !eps.includes('ropCompiler'))
  assert.deepEqual(await box(),saved)
  await el('#tab-Ram').click()
  const cells=el('#panel-Ram input.hex-cell:enabled')
  await cells.first().click()
  await cells.first().dragTo(cells.nth(2))
  await page.waitForTimeout(150)
  assert.deepEqual(writes,[])
  const solar=await show('fx82SOLARII')
  assert.ok(!solar.includes('rop') && !solar.includes('ropCompiler'))
  console.log('PASS menu, cursor, tabs, dock resizing, shared layout, hex drag')
}finally{
  await browser.close()
  for(const url of opened)await fetch(url,{method:'DELETE'})
}
