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
  await page.mouse.click(5,5,{button:'right'})
  assert.equal(await el('.menu').count(),0)
  await page.locator('.device-menu').click()
  assert.equal(await el('.menu > :first-child').getAttribute('href'),'/')
  assert.equal(await el('.menu > button').count(),4)
  assert.equal(await el('.machine').evaluate(node=>node.style.transform),'')
  if(folder==='fx-5800p'){
    await el('.menu button').first().click()
    await el('.zoom-controls input').fill('110')
    assert.equal(await el('.machine').evaluate(node=>node.style.transform),'scale(1.1)')
    await page.reload()
    await el('.machine').waitFor()
    assert.equal(await el('.machine').evaluate(node=>node.style.transform),'scale(1.1)')
    await el('.device-menu').click()
  }
  await el('.menu button[aria-expanded]').click()
  await el('#tab-hardware').waitFor()
  return el('[role=tab]').evaluateAll(items=>items.map(t=>t.id.slice(4)).filter(id=>!id.startsWith('plugin-')))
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
  assert.deepEqual(tabs,'files hardware labels watch calls code rop points locks ropCompiler snapshots bitmap Rom Ram PRam Flash All instance'.split(' '))
  await el('#tab-instance').click()
  const opacity=()=>el('aside.debug').evaluate(node=>getComputedStyle(node).opacity)
  const sliders=el('.panel-opacity input')
  await sliders.first().fill('85')
  await sliders.last().fill('45')
  assert.equal(await opacity(),'0.85')
  await page.mouse.click(8,150)
  assert.equal(await opacity(),'0.45')
  await el('.debug-bar strong').click()
  assert.equal(await opacity(),'0.85')
  await drag('.debug-bar strong',-140,70)
  await drag('.grip',70,50)
  const saved=await box()
  assert.equal(saved.width,434)
  assert.equal(saved.y,114)
  await el('.debug-bar button').nth(1).click()
  assert.equal(await opacity(),'1')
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
  await page.goto(base+'/debugger/#?id='+models.find(m=>m.folder==='fx-5800p').id)
  await el('#tab-hardware').click()
  const ranges=el('#panel-hardware .sliders.sub input[type=range]')
  await ranges.first().waitFor()
  for(const width of [900,350]){
    await page.setViewportSize({width,height:800})
    const rows=await ranges.evaluateAll(inputs=>inputs.map(input=>{
      const rail=input.getBoundingClientRect()
      const value=input.closest('label').querySelector('output').getBoundingClientRect()
      return [rail.left,rail.right,value.right,rail.top>=value.bottom]
    }))
    assert.ok(rows.length>1)
    assert.ok(rows[0][1]>rows[0][0])
    for(const row of rows){
      assert.deepEqual(row,rows[0])
      assert.equal(row[3],width===350)
    }
    console.log('PASS hardware sliders',width,rows.length,rows[0])
  }
  console.log('PASS menu, cursor, tabs, dock resizing, shared layout, hex drag')
}finally{
  await browser.close()
  for(const url of opened)await fetch(url,{method:'DELETE'})
}
