// Run against an isolated server containing the generated CWII fixture.
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {decode} from '@msgpack/msgpack'
import {base,models} from './debug-client.mjs'
const {chromium}=createRequire(import.meta.url)('playwright')
assert.ok(process.env.EMU_URL)
const model=models.find(m=>m.folder==='fixture-cwii' && m.state==='off')
assert.ok(model)
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
let started=false
try {
  assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:model.id})).status,204)
  started=true
  for(const handles of [true,false]){
    const page=await browser.newPage({locale:'en-US'})
    page.setDefaultTimeout(9000)
    const commands=[]
    page.on('websocket',ws=>ws.on('framesent',({payload})=>{
      const msg=decode(payload)
      if(msg[0]==='debug')commands.push(msg[3])
    }))
    // Simulate a user-selected read-only file. Keep the timestamp unchanged
    // so content replacement cannot depend on timestamp resolution.
    await page.addInitScript(enabled=>{
      window.contents='first = { 0000 = "00" }'
      window.showOpenFilePicker=enabled?async()=>{
        if(window.cancelNext)throw new DOMException('cancel','AbortError')
        return [{name:'配置.txt',getFile:async()=>new File([window.contents],'配置.txt',{lastModified:1})}]
      }:undefined
    },handles)
    await page.goto(base+'/debugger/?id='+model.id)
    await page.locator('#tab-rop').click()
    const panel=page.locator('#panel-rop')
    await panel.locator('.rop-tabs button').last().click()
    const fileBar=panel.locator('.file-bar')
    const open=fileBar.locator('button').first()
    const automatic=fileBar.locator('input[type=checkbox]')
    const list=panel.locator('.rop-custom')
    if(handles){
      await open.click()
      await list.getByText('first',{exact:true}).waitFor()
      await page.evaluate(()=>{window.cancelNext=true})
      await open.click()
      await page.evaluate(()=>{window.contents='unfinished = {'})
      await panel.locator('[role=alert]').waitFor()
      assert.equal(await list.innerText(),'first')
      await page.evaluate(()=>{window.contents='second = { 0000 = "00" }'})
      await list.getByText('second',{exact:true}).waitFor()
      await automatic.uncheck()
      await page.evaluate(()=>{window.contents='third = { 0000 = "00" }'})
      await page.waitForTimeout(1400)
      assert.equal(await list.innerText(),'second')
      await panel.locator('button:has-text("Reload")').click()
      await list.getByText('third',{exact:true}).waitFor()
      assert.equal(commands.filter(cmd=>cmd==='ropCustomLoad').length,3)
    }else{
      const [dialog]=await Promise.all([page.waitForEvent('filechooser'),open.click()])
      await dialog.setFiles({name:'sample.txt',mimeType:'text/plain',buffer:Buffer.from('fallback = { 0000 = "00" }')})
      await list.getByText('fallback',{exact:true}).waitFor()
      assert.equal(await automatic.count(),0)
    }
    assert(!commands.includes('ropCustomApply'))
    await fileBar.locator('button').last().click()
    await panel.locator('textarea:not([readonly])').waitFor()
    await page.close()
    console.log('PASS',handles?'auto-refresh, cancellation, invalid save, manual reload':'file input fallback')
  }
}finally{
  await browser.close()
  if(started)await fetch(base+'/api/instances/'+model.id,{method:'DELETE'})
}
