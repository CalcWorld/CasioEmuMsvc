import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
const {chromium}=createRequire(import.meta.url)('playwright')
const base=process.env.EMU_URL||'http://127.0.0.1:18796'
const models=(await(await fetch(base+'/api/models')).json()).models
const browser=await chromium.launch({headless:true,executablePath:process.env.CHROMIUM})
const errors=[]
async function run(folder,color,full){
  const m=models.find(x=>x.folder===folder)
  assert.equal(m?.state,'off',folder)
  const url=base+'/api/instances/'+m.id
  const page=await browser.newPage({locale:'zh-CN',viewport:{width:850,height:680},deviceScaleFactor:1.25})
  page.on('pageerror',e=>errors.push(e.message))
  page.setDefaultTimeout(4000)
  const wait=ms=>page.waitForTimeout(ms)
  const tab=t=>page.click('#tab-'+t)
  async function scroll(id,selector,step){
    await tab(id)
    const list=page.locator('#panel-'+id+' .virtual')
    const nodes=list.locator(selector)
    await nodes.first().waitFor()
    await wait(200)
    const attr=id==='code'?'data-line':'data-addr'
    const head=async()=>Number(await nodes.first().getAttribute(attr))
    let n=await head()
    const sample=await nodes.first().elementHandle()
    const count=await nodes.count()
    await list.hover()
    for(const delta of [24,48,768,1536,-24]){
      await page.mouse.wheel(0,delta*1.25)
      await wait(140)
      n+=delta/24*step
      assert.equal(await head(),n,id+' '+delta)
      assert.equal(await nodes.count(),count)
      assert.ok(await sample.evaluate(el=>el.isConnected))
    }
    const thumb=list.locator('.virtual-rail div')
    const box=await thumb.boundingBox()
    await page.mouse.move(box.x+5,box.y+4)
    await page.mouse.down()
    for(const dy of [60,120,190,260,140]){
      await page.mouse.move(box.x+5,box.y+4+dy)
      await wait(110)
      assert.ok(Math.abs((await thumb.boundingBox()).y-box.y-dy)<2,id+' drag '+dy)
    }
    await page.mouse.up()
    await list.focus()
    await page.keyboard.press('End')
    await wait(200)
    const end=await nodes.last().getAttribute(attr)
    assert.ok(Number(end)>1000)
    await page.keyboard.press('Home')
    await wait(200)
    console.log(id,'fixed cells',count,'range',await head(),end)
  }
  async function change(cell){
    await cell.waitFor()
    await wait(200)
    const original=await cell.inputValue()
    const next=(parseInt(original,16)^1).toString(16).toUpperCase().padStart(2,'0')
    await cell.click()
    await page.keyboard.type(next,{delay:40})
    await wait(500)
    assert.equal(await cell.inputValue(),next)
    assert.ok(await cell.evaluate(el=>el.classList.contains('changed')))
    await cell.click()
    await page.keyboard.type(original)
    await wait(250)
    assert.equal(await cell.inputValue(),original)
  }
  try{
    assert.equal((await fetch(url,{method:'POST'})).status,204)
    await page.goto(base+'/emu/?id='+m.id)
    await page.waitForFunction(c=>document.querySelector('.stage')?.style.backgroundColor===c,color)
    console.log('background',folder,color)
    if(!full)return
    await page.goto(base+'/debugger/?id='+m.id)
    await scroll('Ram','input[data-addr]',16)
    const addr=page.locator('#panel-Ram form input')
    await addr.fill('9188')
    await addr.press('Enter')
    await page.locator('#panel-Ram input.marked[data-addr="37256"]').waitFor()
    const marked=await page.locator('#panel-Ram input.marked').count()
    assert.ok(marked>0&&marked<await page.locator('#panel-Ram input[data-addr]').count())
    await addr.fill('9000')
    await addr.press('Enter')
    await change(page.locator('#panel-Ram input[data-addr]').nth(10))
    // A second debugger must not revert a write when an untouched cell loses focus.
    const peer=await browser.newPage()
    try{
      await peer.goto(page.url())
      await peer.click('#tab-Ram')
      const cell=page.locator('#panel-Ram input[data-addr]').nth(10)
      const other=peer.locator('#panel-Ram input[data-addr]').nth(10)
      await other.click()
      const old=await other.inputValue()
      const next=old==='AA'?'55':'AA'
      await cell.click()
      await page.keyboard.type(next)
      await wait(750)
      await other.blur()
      await wait(500)
      assert.equal(await cell.inputValue(),next)
      await cell.click()
      await page.keyboard.type(old)
      await wait(300)
    }finally{await peer.close()}
    await scroll('Rom','input[data-addr]',16)
    await change(page.locator('#panel-Rom input[data-addr]').nth(40))
    await tab('watch')
    await page.locator('.cpu-controls button').first().click()
    const sp=page.locator('[aria-label="SP (HEX)"]')
    await sp.fill('A000')
    await sp.press('Enter')
    await wait(450)
    await page.locator('.watch-more summary').nth(1).click()
    const stack=page.locator('.watch-more .mem-view')
    await change(stack.locator('input[data-addr="40960"]'))
    const range=page.locator('.watch-more input[type=number]').first()
    await range.selectText()
    await range.pressSequentially('2048',{delay:390})
    await range.press('Enter')
    await stack.locator('.virtual').focus()
    await page.keyboard.press('End')
    await wait(250)
    assert.equal(await stack.locator('input[data-addr]').last().getAttribute('data-addr'),'43007')
    await scroll('code','.op-line',1)
    assert.deepEqual(errors,[])
  }finally{await page.close();await fetch(url,{method:'DELETE'})}
}
try{
  await run('fx-999CN CW II [FY528R]','rgb(58, 58, 58)',true)
  await run('fx-991CN X (VerF) [CY239FR]','rgb(77, 77, 77)',false)
}finally{await browser.close()}
