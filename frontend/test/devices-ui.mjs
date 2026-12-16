import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {readFile} from 'node:fs/promises'
import {base,models,connect,until} from './debug-client.mjs'
assert.ok(process.env.EMU_URL,'Set EMU_URL to an isolated service')
const {chromium}=createRequire(import.meta.url)('playwright')
const browser=await chromium.launch({headless:true,executablePath:process.env.CHROMIUM})
// Feed structured-append bytes through the real ClassWiz II capture path.
async function checkQr(m,page){
  const a=connect(m.id)
  const write=async(at,bytes)=>{
    for(const [i,v] of bytes.entries())
      assert.equal((await a.debug('tool','poke','Ram',at+i,v)).error,'')
  }
  const qr=page.locator('#panel-qr')
  try{
    await until(()=>a.frame)
    a.send('pause',true)
    await until(()=>a.frame[2])
    await write(0xef00,[0x9e,0xed])
    await write(0xef0b,[2,1,0,3,0,0,0xe9])
    const part=(i,text)=>[0x30+i,0x10,0x04,text.length,...Buffer.from(text),0]
    await write(0xe900,part(0,'https://'))
    await write(0x91a3,[1])
    await qr.locator('progress[value="1"]').waitFor()
    await write(0xe900,part(1,'example.org/'))
    await write(0xef0c,[2])
    const link=qr.locator('a').first()
    await link.waitFor()
    assert.equal(await link.getAttribute('href'),'https://example.org/')
    await qr.locator('summary').first().click()
    assert.equal(await qr.locator('details pre').first().textContent(),'https://example.org/')
    await qr.locator('details button').first().click()
    await qr.locator('details button').getByText('✓').waitFor()
    assert.equal(await page.evaluate(()=>navigator.clipboard.readText()),'https://example.org/')
  }finally{a.ws.close()}
}
async function run(m){
  assert.equal(m.state,'off')
  const url=base+'/api/instances/'+m.id
  const c=await browser.newContext({locale:'zh-CN',permissions:['clipboard-read','clipboard-write'],viewport:{width:510,height:690}})
  const p=await c.newPage(),errors=[]
  p.setDefaultTimeout(5500)
  p.on('pageerror',e=>errors.push(e.message))
  const el=q=>p.locator(q)
  const click=async q=>el(q).click()
  const tab=k=>click('#tab-'+k)
  const hardware=el('#panel-hardware')
  const buttons=hardware.locator('button')
  const button=i=>buttons.nth(i).click()
  const snap=el('#panel-snapshots')
  const row=snap.locator('.row button[aria-pressed]')
  const shot=async key=>{if(process.env.CAPTURE)await p.screenshot({path:process.env.CAPTURE+'/devices-'+m.hardware+'-'+key+'.png'})}
  try{
    assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:m.id})).status,204)
    await p.goto(base+'/debugger/?id='+m.id)
    await tab('hardware')
    await hardware.locator('canvas').waitFor()
    await hardware.locator('output').first().waitFor()
    await p.waitForTimeout(600)
    await shot('hardware')
    const [png]=await Promise.all([p.waitForEvent('download'),button(0)])
    const bytes=await readFile(await png.path())
    assert.equal(bytes[0],137)
    const [mirror]=await Promise.all([p.waitForEvent('popup'),button(1)])
    await mirror.locator('canvas').waitFor()
    if(m.hardware===5){
      await button(2)
      await p.waitForTimeout(500)
      assert.ok(await hardware.locator('.bar span').first().evaluate(e=>/[1-9]/.test(e.textContent)))
      const [video]=await Promise.all([p.waitForEvent('download'),button(2)])
      const clip=await readFile(await video.path())
      assert.ok(clip.length>100)
      // A non-empty container alone does not guarantee a decodable frame.
      const decoded=await p.evaluate(async bytes=>{
        const v=document.createElement('video')
        const src=URL.createObjectURL(new Blob([new Uint8Array(bytes)]))
        try{
          return await new Promise(resolve=>{
            const timer=setTimeout(()=>resolve(false),4000)
            v.onloadeddata=()=>{clearTimeout(timer);resolve(v.videoWidth>0&&v.videoHeight>0)}
            v.onerror=()=>{clearTimeout(timer);resolve(false)}
            v.src=src
            v.load()
          })
        }finally{URL.revokeObjectURL(src)}
      },Array.from(clip))
      assert.ok(decoded,'short recording must decode')
    }
    const slider=hardware.locator('input[type=range]').first()
    const before=await slider.inputValue()
    await slider.press('ArrowLeft')
    await p.waitForTimeout(160)
    assert.notEqual(await slider.inputValue(),before)
    await buttons.last().click()
    await p.waitForTimeout(600)
    await tab('snapshots')
    await snap.locator('form input').first().fill('测 α')
    await snap.locator('form button').first().click()
    await snap.locator('canvas').waitFor()
    await p.waitForFunction(()=>document.querySelector('#panel-snapshots canvas')?.width!==300)
    await row.last().click({button:'right'})
    await snap.locator('.actions button').first().click()
    await snap.locator('.row button[aria-pressed=true]').waitFor()
    await p.waitForTimeout(120)
    await shot('snapshots')
    await snap.locator('.detail .primary').click()
    const [archive]=await Promise.all([p.waitForEvent('download'),snap.locator('.detail button').nth(1).click()])
    const count=await row.count()
    await snap.locator('input[type=file]').setInputFiles({name:'test.snapshot',mimeType:'application/octet-stream',buffer:await readFile(await archive.path())})
    await row.nth(count).waitFor()
    p.on('dialog',d=>d.accept())
    await row.last().click()
    await snap.locator('.detail .delete').click()
    await row.nth(count).waitFor({state:'detached'})
    await row.nth(count-2).click()
    await snap.locator('.detail .delete').click()
    await row.nth(count-2).waitFor({state:'detached'})
    if(await el('#tab-qr').count()){
      await tab('qr')
      await el('#panel-qr h4').waitFor()
      if(m.hardware===5 && m.real)await checkQr(m,p)
      await shot('qr')
    }
    assert.equal(await el('[role=alert]').count(),0)
    assert.deepEqual(errors,[])
    console.log('PASS',m.folder,bytes.length)
  }catch(e){
    console.log(m.folder,errors,await el('[role=alert]').allTextContents())
    await shot('fail')
    throw e
  }finally{
    await c.close()
    await fetch(url,{method:'DELETE'})
  }
}
try{
  for(const m of models)if(process.argv.length===2||process.argv.slice(2).includes(m.folder))await run(m)
}finally{await browser.close()}
