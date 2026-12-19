import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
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
        const cell=page.locator('#panel-'+name+' input[data-addr="'+address+'"]:enabled')
        await cell.waitFor()
        assert.ok(await cell.isEditable(),name)
        const old=await cell.inputValue()
        assert.equal(old.length,width)
        for(const value of [(parseInt(old,16)^1).toString(16).padStart(width,'0').toUpperCase(),old]){
          await cell.click()
          await page.keyboard.type(value)
          await page.waitForTimeout(400)
          assert.equal(await cell.inputValue(),value,name)
        }
      }
      await tab('watch')
      await page.locator('.reg-grid input:disabled').first().waitFor()
    }
    await page.locator('.cpu-controls button').first().click()
    await page.locator('.reg-grid input:enabled').first().waitFor()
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
    const cell=page.locator('#panel-'+space+' .mem-row input').nth(10)
    await cell.waitFor()
    await capture('memory')
    const value=await cell.inputValue()
    await cell.click()
    const next=(parseInt(value,16)^1).toString(16).padStart(value.length,'0')
    await page.keyboard.type(next)
    await page.waitForTimeout(450)
    assert.equal((await cell.inputValue()).toUpperCase(),next.toUpperCase())
    await cell.click()
    await page.keyboard.type(value)
    await cell.click({button:'right'})
    await page.locator('#panel-'+space+' .sub button').nth(1).click()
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
    await other.locator('.debug-bar button').first().click()
    await other.locator('aside.floating').waitFor()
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
