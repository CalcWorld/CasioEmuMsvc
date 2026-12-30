// Run against dedicated models from CasioEmuMsvc/tests/debugger_parity_fixtures.py.
import assert from 'node:assert/strict'
import {readFile} from 'node:fs/promises'
import {createRequire} from 'node:module'
import {base,connect,models,until} from './debug-client.mjs'
const {chromium}=createRequire(import.meta.url)('playwright')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
const errors=[]
const addr=(a)=>a.toString(16).toUpperCase().padStart(5,'0')
const tool=(c)=>async(...cmd)=>{
  const r=await c.debug('tool',...cmd)
  assert.equal(r.error,'',JSON.stringify(cmd))
  return r.data
}
function match(result,pc){
  const i=result.rows.findIndex(r=>r[0]===pc)
  assert.notEqual(i,-1,pc)
  return [result.rows[i],result.display?.[i]]
}
async function addressActions(page,space,address){
  const panel=page.locator('#panel-'+space)
  await panel.locator('.hex-cell[data-addr="'+address+'"]:enabled').click()
  const button=panel.getByRole('button',{name:/⋯/})
  if(await button.getAttribute('aria-expanded')==='false')await button.click()
}
async function run(folder,body){
  const model=models.find(m=>m.folder===folder)
  assert.equal(model?.state,'off',folder)
  assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:model.id})).status,204,folder)
  const a=connect(model.id)
  const context=await browser.newContext({locale:'en-US',viewport:{width:1360,height:900},acceptDownloads:true})
  try{
    await until(()=>a.frame)
    a.send('pause',true)
    await until(()=>a.frame[2])
    const page=await context.newPage()
    page.setDefaultTimeout(8500)
    page.on('pageerror',e=>errors.push(e.message))
    await context.route('**/api/startup',route=>route.fulfill({status:204}))
    await page.goto(base+'/debugger/#?id='+model.id)
    const tab=async id=>page.locator('#tab-'+id).click()
    await tab('code')
    const code=page.locator('#panel-code')
    // T4x uses a 16-bit word address in the existing Code UI.
    const fmt=a=>folder==='fixture-t4x'?addr(a).slice(1):addr(a)
    const row=a=>code.locator('.op-line').filter({has:page.getByText(fmt(a),{exact:true})})
    const chosen=a=>code.locator('.op-line.chosen').getByText(fmt(a),{exact:true}).waitFor()
    const go=async a=>{
      const field=code.locator('.bar form input').first()
      await field.fill(addr(a))
      await field.press('Enter')
    }
    await body({a,t:tool(a),page,tab,code,row,chosen,go})
  }finally{
    a.ws.close()
    await context.close()
    assert.equal((await fetch(base+'/api/instances/'+model.id,{method:'DELETE'})).status,204)
  }
}

try{
  await run('fixture-browser',async({a,t,page,tab,code,row,chosen,go})=>{
    const raw=await t('code',0x180,true,32)
    assert.equal(Object.hasOwn(raw,'display'),false)
    assert.equal(Object.hasOwn(raw,'scope'),false)
    const next=await t('code',0x210,true,16,true)
    assert.deepEqual(next.scope,['fixture_call',''])
    const rendered=await t('code',0x180,true,32,true)
    assert.deepEqual(raw.rows,rendered.rows)
    const [bne,visible]=match(rendered,0x180)
    assert.equal(bne.length,6)
    assert.match(bne[2],/BNE\s+\$/)
    assert.equal(bne[3],0x184)
    assert.match(visible,/BNE\s+\.loop_target/)
    assert.match(match(rendered,0x184)[1],/BL\s+fixture_call/)
    await go(0x180);await chosen(0x180)
    assert.match(await row(0x180).locator('code').innerText(),/BNE\s+\.loop_target/)
    assert.match(await row(0x180).locator('code').getAttribute('title'),/0x00184$/)
    await row(0x180).getByRole('button',{name:'↗ .loop_target'}).click()
    await chosen(0x184)

    await code.locator('.virtual').press('ArrowDown')
    await go(0x210);await chosen(0x210)
    await page.waitForFunction(()=>document.querySelector('.code-scope')?.textContent==='fixture_call')
    await go(0x184);await chosen(0x184)
    await page.keyboard.press('Control+f')
    const search=code.locator('form.bar')
    await search.locator('select').selectOption({label:'Hex'})
    await search.locator('input').fill('C801')
    await search.locator('input').press('Enter')
    await chosen(0x180)
    await row(0x190).locator('code').click()
    await chosen(0x190)
    await page.keyboard.press('F3')
    await chosen(0x188) // Still the next match after search hit 0x180.
    await code.locator('.virtual').press('End')
    await page.keyboard.press('F3')
    await chosen(0x190)
    await page.keyboard.press('F3')
    await chosen(0x180)
    await page.keyboard.press('Escape')
    await go(0x190);await chosen(0x190)
    await go(0x186) // second word of BL, not an instruction boundary.
    await code.getByRole('status').filter({hasText:/0x00186/}).waitFor()
    await chosen(0x190)

    const download=page.waitForEvent('download')
    await code.getByRole('button',{name:'Export...'}).click()
    const file=await download
    assert.equal(file.suggestedFilename(),'disassembly.txt')
    const listing=await readFile(await file.path(),'utf8')
    assert.match(listing,/^180\tC801\tBNE\s+\.loop_target$/m)
    assert.match(listing,/^184\tF001 0200\tBL\s+fixture_call$/m)
    assert.doesNotMatch(listing,/^180\t[^\n]*\$/m)

    assert.equal((await a.debug('write','PC',0x300)).error,'')
    a.send('pause',false);await until(()=>!a.frame[2])
    for(const write of [false,true]){
      await tab('Ram')
      const field=page.locator('#panel-Ram form input')
      await field.fill('D040');await field.press('Enter')
      await addressActions(page,'Ram',0xd040)
      await page.getByRole('button',{name:write?'Find Write Access':'Find Read Access',exact:true}).click()
      await page.locator('#panel-points').waitFor()
      const b=(await t('points')).memory.find(i=>i[0]===0xd040&&i[1]===write)
      assert.deepEqual(b?.slice(0,4),[0xd040,write,true,false])
      await new Promise(r=>setTimeout(r,200))
      assert.equal(a.frame[2],false)
      assert.ok((await t('hits',0xd040,write)).length,write?'write':'read')
    }
    await t('break',0xd040,false,false,false,true,false,0,255,7)
    await tab('Ram')
    await addressActions(page,'Ram',0xd040)
    await page.getByRole('button',{name:'Find Read Access',exact:true}).click()
    await page.locator('#panel-points').waitFor()
    const prior=(await t('points')).memory.find(i=>i[0]===0xd040&&!i[1])
    assert.equal(prior[2],false);assert.equal(prior[3],true);assert.equal(prior[7],7)
    console.log('PASS nX raw/presentation/export, linked operand, F3, safe jump, read and write monitors')
  })
  await run('fixture-eps-flash',async({a,t,page,code,row,chosen,go})=>{
    const caps=await t('caps')
    assert.equal(caps.unit,'word')
    assert.deepEqual(caps.spaces.find(s=>s[0]==='Rom'),['Rom',0,0x30000,8,false])
    assert.deepEqual(caps.spaces.find(s=>s[0]==='Flash'),['Flash',0x30000,0x10000,8,false])
    assert.deepEqual(await t('readCode','Code',0x30000,1),[0x4e5a])
    const [op,display]=match(await t('code',0x20,true,32,true),0x20)
    assert.match(op[2],/LJMP\s+0x18000/)
    assert.match(display,/LJMP\s+flash_entry/)
    // Repeated real ePS ROM ↔ Flash destinations exercise variable label
    // rows and overlapping page prefetch after both manual and linked jumps.
    for(let attempt=0;attempt<4;attempt++){
      await go(0x20);await chosen(0x20)
      await page.waitForTimeout(220)
      assert.equal(await row(0x20).evaluate(el=>el.classList.contains('chosen')),true)
      await row(0x20).getByRole('button',{name:'↗ flash_entry'}).click()
      await chosen(0x18000)
      await page.waitForTimeout(220)
      assert.equal(await row(0x18000).evaluate(el=>el.classList.contains('chosen')),true)
    }
    await code.getByRole('button',{name:'Flash ↗',exact:true}).click()
    const flash=page.locator('#panel-Flash input.chosen[data-addr="196608"]')
    await flash.waitFor()
    assert.equal(await flash.inputValue(),'4E')
    assert.equal((await a.debug('tool','poke','Rom',0x30000,0x55)).error,'invalid')
    await flash.click()
    await page.keyboard.type('5C')
    for(let i=0;i<30;i++){
      if((await t('readCode','Code',0x30000,1))[0]===0x5c5a)break
      await new Promise(r=>setTimeout(r,15))
    }
    assert.deepEqual(await t('readCode','Code',0x30000,1),[0x5c5a])
    await t('writeBlock','Code',0x30000,[0x5a,0x4e])
    assert.deepEqual([...((await t('memory','Flash',0x30000,2)).data)],[0x4e,0x5a])
    await addressActions(page,'Flash',0x30000)
    await page.locator('#panel-Flash').getByRole('button',{name:'Code ↗',exact:true}).click()
    await chosen(0x18000)
    console.log('PASS ePS Flash boundary, symbol and code↔Flash links, physical vs logical byte order')
  })
  await run('fixture-t4x',async({t,row,chosen,go})=>{
    const [raw,display]=match(await t('code',0x100,true,32,true),0x100)
    assert.equal(raw[3],0x101)
    assert.equal(display,raw[2])
    assert.match(display,/CALL 0101/)
    await go(0x100);await chosen(0x100)
    await row(0x100).getByRole('button',{name:/0x0101/}).click()
    await chosen(0x101)
    console.log('PASS T4x word addresses, original numeric operand and branch target')
  })
  assert.deepEqual(errors,[])
}finally{await browser.close()}
