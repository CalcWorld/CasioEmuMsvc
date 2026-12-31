import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
const byteText=cell=>cell.evaluate(el=>el instanceof HTMLInputElement?el.value:el.textContent)
const {chromium}=createRequire(import.meta.url)('playwright')
const base=process.env.EMU_URL||'http://127.0.0.1:18796'
const models=(await(await fetch(base+'/api/local/models')).json()).models
const browser=await chromium.launch({headless:true,executablePath:process.env.CHROMIUM})
try{
for(const folder of process.argv.slice(2).length?process.argv.slice(2):['fx-991CN X (VerF) [CY239FR]','ELW550TG','ti30xb-svg']){
  const model=models.find(m=>m.folder===folder)
  assert.equal(model?.state,'off',folder)
  const url=base+'/api/instances/'+model.id
  const context=await browser.newContext({locale:'zh-CN',viewport:{width:850,height:680}})
  const page=await context.newPage()
  page.setDefaultTimeout(4500)
  const errors=[]
  page.on('pageerror',e=>{errors.push(e.message);console.log(e.message)})
  const tab=async id=>page.locator('#tab-'+id).click()
  try{
    assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:model.id})).status,204)
    await page.goto(base+'/debugger/#?id='+model.id)
    await page.locator('#tab-watch').waitFor()
    if(await page.locator('#tab-WRAM').count()){
      for(const [name,address,width] of [['Registers',63,1],['WRAM',0x4ff,1],['DRAM',0x1fff,2],['Rom',0x1ffff,2]]){
        await tab(name)
        const addr=page.locator('#panel-'+name+' form input')
        await addr.fill(address.toString(16))
        await addr.press('Enter')
        const cell=page.locator('#panel-'+name+' .hex-cell[data-addr="'+address+'"]:enabled')
        await cell.waitFor()
        await cell.click()
        assert.ok(await cell.isEditable(),name)
        const old=await byteText(cell)
        assert.equal(old.length,width)
        for(const value of [(parseInt(old,16)^1).toString(16).padStart(width,'0').toUpperCase(),old]){
          await cell.click()
          // Reproduce a collapsed caret on restore even on browsers that retain the selection.
          if(value===old)await cell.evaluate(el=>el.setSelectionRange(0,0))
          await page.keyboard.type(value)
          await page.waitForTimeout(400)
          assert.equal(await byteText(cell),value,name)
        }
      }
      await tab('watch')
      await page.locator('.reg-grid input:disabled').first().waitFor()
    }
    await page.locator('.cpu-controls button').first().click()
    await page.locator('.reg-grid input:enabled').first().waitFor()
    const reg=name=>page.locator('[aria-label="'+name+' (HEX)"]')
    if(await reg('ER0').count()){
      for(let i=0;i<16;i+=2){
        assert.match(await reg('ER'+i).inputValue(),/^[0-9A-F]{4}$/)
        assert.ok(await reg('ER'+i).isDisabled())
      }
      // Reproduce both reported values on the generated fixture only.
      if(folder==='fixture-cwii'){
        const saved=[]
        for(const [name,value] of [['R0','02'],['R1','00'],['R4','0E'],['R5','0A']]){
          saved.push([name,await reg(name).inputValue()])
          await reg(name).fill(value)
          await reg(name).press('Enter')
          await page.waitForFunction(([name,v])=>document.querySelector('[aria-label="'+name+' (HEX)"]').value===v,[name,value])
        }
        assert.equal(await reg('ER0').inputValue(),'0002')
        assert.equal(await reg('ER4').inputValue(),'0A0E')
        for(const [name,value] of saved){
          await reg(name).fill(value)
          await reg(name).press('Enter')
        }
      }
    }else if(await reg('LCDAR').count()){
      assert.match(await reg('LCDAR').inputValue(),/^[0-9A-F]{5}$/)
      assert.match(await reg('STKPTR').inputValue(),/^[0-9A-F]{4}$/)
    }else{
      assert.match(await reg('R0').inputValue(),/^[0-9A-F]$/)
      assert.match(await reg('SP').inputValue(),/^[0-9A-F]{2}$/)
    }
    const original=(await reg('PC').boundingBox()).height
    for(const size of [7,21,13]){
      await tab('instance')
      await page.locator('.panel-font select').selectOption(String(size))
      const heights=await page.evaluate(()=>['.tab-strip','#tab-instance','.tab-picker select','.panel-font select'].map(
        selector=>document.querySelector(selector).getBoundingClientRect().height))
      assert.ok(Math.abs(heights[0]-46*size/13)<1)
      assert.ok(heights.slice(1,3).every(h=>h>0&&h<=heights[0]))
      assert.ok(Math.abs(heights[3]-32*size/13)<2,JSON.stringify({size,heights}))
      if(size===7){
        await page.reload()
        await tab('instance')
        assert.equal(await page.locator('.panel-font select').inputValue(),'7')
      }
      await tab('watch')
      const h=(await reg('PC').boundingBox()).height
      assert.ok(Math.abs(h-original*size/13)<2,JSON.stringify({size,h,original}))
    }
    // Reloading the only debugger may resume the worker. Wait for its frame.
    await reg('PC').waitFor()
    if(await reg('PC').isDisabled())await page.locator('.cpu-controls button').first().click()
    await page.locator('.reg-grid input:enabled').first().waitFor()
    console.log('PASS register widths and font sizes',folder)
    await tab('code')
    await page.locator('.op-line.current').waitFor()
    const capture=async name=>{if(process.env.CAPTURE)await page.screenshot({path:process.env.CAPTURE+'/'+name+'.png'})}
    await capture('code')
    await page.locator('.op-line.current button').first().click()
    await page.locator('.op-line.current .dot').waitFor()
    await tab('points')
    await page.locator('#panel-points .bar button').nth(1).click()
    await page.locator('#panel-points .addr').first().click()
    await page.locator('.op-line.current .dot').click()
    await page.waitForSelector('.op-line.current .dot',{state:'hidden'})
    const space=await page.locator('#tab-Ram').count()?'Ram':'WRAM'
    await tab(space)
    await page.locator('#panel-'+space+' .virtual').press('Home')
    const slot=page.locator('#panel-'+space+' .mem-row [data-cell-addr]').nth(10)
    await slot.waitFor({state:'attached'})
    const cell=page.locator('#panel-'+space+' [data-addr="'+await slot.getAttribute('data-cell-addr')+'"]')
    await cell.waitFor()
    await capture('memory')
    const value=await byteText(cell)
    await cell.click()
    const next=(parseInt(value,16)^1).toString(16).padStart(value.length,'0')
    await page.keyboard.type(next)
    await page.waitForTimeout(450)
    assert.equal((await byteText(cell)).toUpperCase(),next.toUpperCase())
    await cell.click()
    await page.keyboard.type(value)
    await cell.click()
    await page.locator('#panel-'+space).getByRole('button',{name:/⋯/}).click()
    await page.locator('#panel-'+space+' .memory-actions button').nth(1).click()
    await page.locator('#panel-points .sub button.primary').waitFor()
    await capture('points')
    if(await page.locator('#tab-locks').count()){
      await tab('locks')
      await page.locator('#panel-locks form input').fill(space==='Ram'&&folder.startsWith('fx')?'D030':'100')
      await page.locator('#panel-locks form button').click()
      await page.locator('#panel-locks .sub input[type=checkbox]').check()
      await tab('labels')
      await page.locator('#panel-labels input').fill('A')
      if(await page.locator('#tab-Regs').count()){
        await page.locator('#panel-labels input').fill('LCDARL')
        await page.locator('#panel-labels .addr').first().click()
        await page.locator('#panel-Regs input.chosen[data-addr="34"]').waitFor()
      }
    }
    await tab('watch')
    const other=await page.context().newPage()
    other.setDefaultTimeout(5000)
    other.on('pageerror',e=>errors.push(e.message))
    await other.goto(base+'/emu/#?id='+model.id+'&debug=docked')
    await other.locator('#tab-code').click()
    await other.locator('.op-line.current').waitFor()
    await other.locator('.op-line.current button').first().click()
    await tab('code')
    await page.locator('.op-line.current .dot').waitFor()
    await page.locator('.op-line.current .dot').click()
    await other.locator('.op-line.current .dot').waitFor({state:'hidden'})
    await other.locator('.debug-bar .toggle-dock').click()
    await other.locator('aside.floating').waitFor()
    await other.setViewportSize({width:390,height:800})
    for(const size of [7,21,13]){
      await other.locator('#tab-instance').click()
      await other.locator('.panel-font select').selectOption(String(size))
      const fold=other.locator('.debug-bar [aria-expanded]')
      const heights=await other.evaluate(()=>['.debug-bar','.tab-strip','.panel-font select'].map(
        selector=>Math.round(document.querySelector(selector).getBoundingClientRect().height)))
      assert.equal(heights[0],Math.round(40*Math.max(.75,Math.min(1.25,size/13))))
      await fold.click()
      assert.equal(Math.round((await other.locator('aside.debug').boundingBox()).height),heights[0])
      await fold.click()
      await other.locator('.tab-strip').first().waitFor()
      console.log(folder,size,'title, tabs, font selector',heights)
    }
    await other.close()
    await page.bringToFront()
    await page.keyboard.press('Control+f')
    await page.locator('#panel-code form.bar input').fill((await page.locator('.op-line.current em').innerText()).trim())
    await page.keyboard.press('Enter')
    await page.keyboard.press('Escape')
    await page.keyboard.press('Control+g')
    await page.locator('.op-line.current').waitFor()
    await page.setViewportSize({width:340,height:590})
    await tab('code')
    await page.locator('.op-line.current.chosen').waitFor()
    await capture('narrow')
    assert.equal(await page.locator('[role=alert]').count(),0)
    assert.deepEqual(errors,[])
    console.log('PASS UI',folder)
  }catch(e){console.log((await page.locator('body').innerText()).slice(0,450));throw e}
  finally{await context.close();await fetch(url,{method:'DELETE'})}
}
} finally {await browser.close()}
