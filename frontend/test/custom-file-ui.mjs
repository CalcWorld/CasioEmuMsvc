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
    // Use a structured-cloneable handle in the isolated browser profile.
    await page.addInitScript(enabled=>{
      window.save=async text=>{
        const dir=await navigator.storage.getDirectory()
        const handle=await dir.getFileHandle('配置.txt',{create:true})
        const writer=await handle.createWritable()
        await writer.write(text)
        await writer.close()
        return handle
      }
      window.showOpenFilePicker=enabled?async()=>{
        if(window.cancelNext)throw new DOMException('cancel','AbortError')
        return [await window.save('first = { 0000 = "00" }')]
      }:undefined
    },handles)
    await page.goto(base+'/debugger/?id='+model.id)
    await page.locator('#tab-rop').click()
    const panel=page.locator('#panel-rop')
    await panel.locator('.rop-tabs button').last().click()
    const fileBar=panel.locator('.file-bar')
    const open=fileBar.locator('button').first()
    const automatic=fileBar.locator('input[type=checkbox]').first()
    const list=panel.locator('.rop-custom')
    if(handles){
      await open.click()
      await list.getByText('first',{exact:true}).waitFor()
      const remember=fileBar.locator('input[type=checkbox]').last()
      assert.equal(await remember.isChecked(),true)
      await page.reload()
      await page.locator('#tab-rop').click()
      await panel.locator('.rop-tabs button').last().click()
      await fileBar.getByText(/配置.txt/).waitFor()
      await list.getByText('first',{exact:true}).waitFor()
      assert.equal(await remember.isChecked(),true)
      await page.evaluate(()=>{window.cancelNext=true})
      await open.click()
      await panel.evaluate(el=>{
        window.toggles=0
        new MutationObserver(records=>{window.toggles+=records.length}).observe(el.querySelector('.rop-form'),
          {attributes:true,attributeFilter:['disabled'],subtree:true})
        return window.save('# name = {\n#   address = "AA BB"\n# }\n')
      })
      await panel.locator('[role=status]').waitFor()
      assert.equal(await panel.locator('[role=alert]').count(),0)
      assert.equal(await list.innerText(),'first')
      await page.evaluate(()=>window.save('unfinished = {'))
      await panel.locator('[role=alert]').waitFor()
      assert.equal(await list.innerText(),'first')
      await page.evaluate(()=>window.save('second = { 0000 = "00" }'))
      await list.getByText('second',{exact:true}).waitFor()
      assert.equal(await page.evaluate(()=>window.toggles),0)
      await automatic.uncheck()
      await page.evaluate(()=>window.save('third = { 0000 = "00" }'))
      await page.waitForTimeout(1400)
      assert.equal(await list.innerText(),'second')
      await panel.locator('button:has-text("Reload")').click()
      await list.getByText('third',{exact:true}).waitFor()
      assert.equal(commands.filter(cmd=>cmd==='ropCustomLoad').length,6)
    }else{
      const [dialog]=await Promise.all([page.waitForEvent('filechooser'),open.click()])
      await dialog.setFiles({name:'sample.txt',mimeType:'text/plain',buffer:Buffer.from('fallback = { 0000 = "00" },\nsecond = { 0001 = "01" },')})
      await list.getByText('fallback',{exact:true}).waitFor()
      await list.getByText('second',{exact:true}).waitFor()
      assert.equal(await automatic.count(),0)
    }
    assert(!commands.includes('ropCustomApply'))
    await fileBar.locator('button').last().click()
    await panel.locator('textarea:not([readonly])').waitFor()
    if(handles){
      await page.reload()
      await page.locator('#tab-rop').click()
      await panel.locator('.rop-tabs button').last().click()
      await panel.locator('.file-bar button:first-child:enabled').waitFor()
      assert.equal(await automatic.count(),0)
    }
    await page.close()
    console.log('PASS',handles?'auto-refresh, cancellation, invalid save, manual reload':'file input fallback')
  }
}finally{
  await browser.close()
  if(started)await fetch(base+'/api/instances/'+model.id,{method:'DELETE'})
}
