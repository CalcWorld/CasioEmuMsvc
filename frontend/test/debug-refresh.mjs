import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {decode} from '@msgpack/msgpack'
import {base,models,connect,until} from './debug-client.mjs'
const {chromium}=createRequire(import.meta.url)('playwright')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})

async function check(folder,run) {
  const model=models.find(m=>m.folder===folder)
  assert.equal(model?.state,'off',folder)
  const page=await browser.newPage({viewport:{width:1920,height:1080}})
  const errors=[],streams=new Map()
  let reads=0
  page.setDefaultTimeout(6000)
  page.on('pageerror',e=>errors.push(e.message))
  page.on('websocket',ws=>ws.on('framesent',({payload})=>{
    const m=decode(payload)
    if(m[0]==='subscribe') streams.set(m[1],m[4])
    if(m[0]==='unsubscribe') streams.delete(m[1])
    if(m[0]==='debug'&&m[3]==='ropCompiler') reads++
  }))
  try {
    await page.goto(base+'/debugger/#?id='+model.id)
    await run(page,model,streams)
    assert.deepEqual(errors,[])
    assert.equal(reads,0,'compiler should use a change-only subscription')
    console.log('PASS',folder,streams.size,'streams',reads,'compiler reads')
  } finally {
    await page.close()
    await fetch(base+'/api/instances/'+model.id,{method:'DELETE'})
  }
}
try {
  await check('fx-991CN X (VerF) [CY239FR]',async(page,model)=>{
    await page.locator('#tab-ropCompiler').click()
    await page.locator('.compiler-metrics').waitFor()
    const peer=connect(model.id)
    try {
      await until(()=>peer.frame)
      peer.send('pause',true)
      await until(()=>peer.frame[2])
      const revision=peer.frame[7]
      assert.equal((await peer.debug('tool','ropCompiler')).error,'')
      await page.waitForTimeout(2000)
      assert.equal(peer.frame[7],revision)
      const source='hex 31 32'
      assert.equal((await peer.debug('tool','ropCompilerCompile',source,0x8154)).error,'')
      await page.waitForFunction(text=>document.querySelector('.source-editor textarea')?.value===text,source)
    } finally {peer.ws.close()}
  })
  await check('fx-5800p',async(page,model,streams)=>{
    await page.locator('#tab-Flash').waitFor({state:'attached'})
    await page.evaluate(()=>{
      const tabs=[...document.querySelectorAll('[id^=tab-]')].map(t=>t.id.slice(4))
      const groups=tabs.filter(t=>!['instance','labels','ropCompiler'].includes(t)).map(active=>({tabs:[active],active}))
      groups[0].tabs.push(...tabs.filter(t=>!groups.some(g=>g.active===t)))
      function tree(gs,level=0){
        if(gs.length===1)return gs[0]
        const h=Math.floor(gs.length/2)
        return {axis:level%2?'y':'x',ratio:.5,a:tree(gs.slice(0,h),level+1),b:tree(gs.slice(h),level+1)}
      }
      localStorage.setItem('casioemu.dock.v1.'+tabs.join('.'),JSON.stringify({tree:tree(groups),active:'watch'}))
    })
    await page.goto('about:blank')
    streams.clear()
    await page.goto(base+'/debugger/#?id='+model.id)
    await page.waitForFunction(()=>document.querySelectorAll('.dock-slot').length>=15)
    await until(()=>[...streams.values()].filter(name=>name==='memory').length>=5)
    await page.waitForTimeout(500)
    assert.ok(await page.locator('.dock-slot:visible').count()>=15)
    assert.equal([...streams.values()].filter(name=>name==='position').length,1)
  })
} finally {await browser.close()}
