// Use a disposable service with a generated CWII fixture.
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {base,models} from './debug-client.mjs'
assert.ok(process.env.EMU_URL)
const {chromium}=createRequire(import.meta.url)('playwright')
const model=models.find(m=>m.folder==='fixture-cwii')
assert.equal(model?.state,'off')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
try{
  assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:model.id})).status,204)
  for(const [mode,width,height] of [['floating',495,837],['docked',1340,800],['standalone',1280,800],['standalone',350,540]]){
    const page=await browser.newPage({locale:'zh-CN',viewport:{width,height}})
    page.setDefaultTimeout(5000)
    const standalone=mode==='standalone'
    await page.goto(base+(standalone?'/debugger/':'/emu/')+'#?id='+model.id+(standalone?'':'&debug=docked'))
    if(mode==='floating')await page.locator('.toggle-dock').click()
    const panel=page.locator('#panel-ropCompiler')
    for(const size of [13,7,21]){
      await page.locator('#tab-instance').click()
      await page.locator('#debug-font-size').selectOption(String(size))
      await page.locator('#tab-ropCompiler').click()
      await panel.locator('.compiler-metrics').waitFor()
      if(process.env.CAPTURE && mode==='floating' && size===13){
        await panel.evaluate(el=>el.scrollTop=el.scrollHeight)
        await panel.screenshot({path:process.env.CAPTURE+'/compiler-narrow.png'})
      }
      await panel.locator('.output-tabs button').last().click()
      const geometry=await panel.evaluate(p=>{
        const q=s=>p.querySelector(s)
        const db=q('.database-panel')
        const clipped=[...p.querySelectorAll('.compiler-panel,.database-panel,.diagnostics,.panel-title,.output-tabs,.compiler-actions,.database-row')].filter(e=>
          e.scrollHeight>e.clientHeight+2||e.scrollWidth>e.clientWidth+2).map(e=>e.className)
        return {db:db.clientHeight,content:db.scrollHeight,clipped,overflow:p.scrollWidth-p.clientWidth,
          stacked:q('.compiler-panel').offsetTop!==q('.compiler-panel:last-child').offsetTop}
      })
      console.log(mode,width,size,JSON.stringify(geometry))
      assert.deepEqual(geometry.clipped,[])
      assert.ok(geometry.overflow<=2)
      if(size===13)assert.equal(geometry.stacked,!standalone||width<760)
      for(const [index,editor] of [[1,'.output-editor'],[2,'.output-editor'],[0,'.hex-editor']]){
        await panel.locator('.output-tabs button').nth(index).click()
        await panel.locator(editor).waitFor()
        assert.ok(await panel.locator('.compiler-panel:last-child').evaluate(el=>el.scrollHeight<=el.clientHeight+2))
      }
      const input=panel.locator('.database-row textarea')
      await input.fill('1234 example')
      await panel.locator('.draft-actions button').nth(1).click()
      assert.equal(await input.inputValue(),'')
      await panel.locator('.output-tabs button').last().click()
    }
    if(standalone&&width===1280){
      const draft='hex '+'41 '.repeat(4096)
      const source=panel.locator('.source-editor textarea')
      await source.fill(draft)
      await panel.locator('.compiler-actions .primary').click()
      const rows=panel.locator('.hex-row')
      await rows.first().waitFor()
      assert.ok(await rows.count()<50)
      assert.ok(await panel.locator('.source-editor pre span').count()<10)
      const editor=panel.locator('.hex-editor')
      await editor.evaluate(el=>el.scrollTop=el.scrollHeight)
      await panel.getByText('09144',{exact:true}).waitFor()
      await page.locator('#tab-instance').click()
      assert.equal(await rows.count(),0)
      await page.locator('#tab-ropCompiler').click()
      assert.equal(await source.inputValue(),draft)
      await panel.getByText('09144',{exact:true}).waitFor()
      console.log('PASS bounded 4 KiB output, retained draft and scroll')
    }
    await page.close()
  }
}finally{
  await browser.close()
  await fetch(base+'/api/instances/'+model.id,{method:'DELETE'})
}
