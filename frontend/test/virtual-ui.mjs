import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
const byteText=cell=>cell.evaluate(el=>el instanceof HTMLInputElement?el.value:el.textContent)
const {chromium}=createRequire(import.meta.url)('playwright')
const base=process.env.EMU_URL||'http://127.0.0.1:18796'
const models=(await(await fetch(base+'/api/local/models')).json()).models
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
  async function scroll(id,selector,step,list){
    if(!list){
      await tab(id)
      list=page.locator('#panel-'+id+' .virtual')
    }
    const height=id==='trace'?32:24
    const nodes=list.locator(selector)
    await nodes.first().waitFor({state:'attached'})
    await wait(200)
    const attr=step===1?'data-line':'data-cell-addr'
    const head=async()=>Number(await nodes.first().getAttribute(attr))
    let n=await head()
    const fixed=id==='trace'?'.trace-row > *':id==='code'?'.op-line > *':'.mem-row .hex-cell,.mem-row i'
    const slots=await list.evaluateHandle((root,selector)=>{
      const box=root.getBoundingClientRect()
      return Array.from(root.querySelectorAll(selector),el=>{
        const r=el.getBoundingClientRect()
        return {el,x:r.left-box.left,y:r.top-box.top}
      })
    },fixed)
    async function checkSlots(){
      if(id==='code'){
        // Code has real label rows now. Instruction offsets remain contiguous,
        // but the number and y positions of groups depend on visible labels.
        const result=await list.evaluate(root=>{
          const viewport=root.querySelector('.virtual-window').getBoundingClientRect()
          const lines=[...root.querySelectorAll('.op-line')]
          let last,previous=viewport.top
          for(const line of lines){
            const row=Number(line.dataset.line),group=line.parentElement.getBoundingClientRect(),rect=line.getBoundingClientRect()
            if(last!==undefined&&row!==last+1)return 'noncontiguous instructions'
            if(group.top<previous-1||group.bottom>viewport.bottom+1)return 'overlapping or clipped group'
            const label=line.previousElementSibling
            if(label&&label.getBoundingClientRect().bottom>rect.top+1)return 'label overlaps instruction'
            last=row;previous=group.bottom
          }
          return ''
        })
        assert.equal(result,'',id+' variable groups: '+result)
        return
      }
      const mismatch=await list.evaluate((root,{slots,fixed})=>{
        const box=root.getBoundingClientRect()
        const cells=root.querySelectorAll(fixed)
        if(cells.length!==slots.length)return 'count'
        return slots.findIndex(({el,x,y},i)=>{
          // Every physical row cell is fixed. The single movable editor
          // is a separate overlay and is tested by the focus regression.
          const current=cells[i],r=current.getBoundingClientRect()
          return el!==current||x!==r.left-box.left||y!==r.top-box.top
        })
      },{slots,fixed})
      assert.equal(mismatch,-1,id+' changed slot '+mismatch)
    }
    const count=await nodes.count()
    await list.hover()
    // Small deltas accumulate during a gesture. Separate subsequent gestures
    // by more than the list's 250 ms idle timeout.
    for(const deltas of [[8,8,8],[15],[24],[48],[76],[100],[768],[1536],[-24]]){
      for(const delta of deltas)await page.mouse.wheel(0,delta*1.25)
      await wait(280)
      const distance=deltas.reduce((sum,value)=>sum+value,0)
      n+=Math.round(distance/height)*step
      assert.equal(await head(),n,id+' '+deltas)
      if(id!=='code')assert.equal(await nodes.count(),count)
      await checkSlots()
    }
    const thumb=list.locator('.virtual-rail div')
    const box=await thumb.boundingBox()
    await page.mouse.move(box.x+5,box.y+4)
    await page.mouse.down()
    const room=(await list.boundingBox()).height-box.height-(box.y-(await list.boundingBox()).y)
    for(const dy of [.15,.3,.6,.9,.4].map(r=>r*room)){
      await page.mouse.move(box.x+5,box.y+4+dy)
      await wait(110)
      await checkSlots()
      assert.ok(Math.abs((await thumb.boundingBox()).y-box.y-dy)<2,id+' drag '+dy)
    }
    await page.mouse.up()
    await list.focus()
    await page.keyboard.press('End')
    await wait(200)
    await checkSlots()
    await slots.dispose()
    const end=await nodes.last().getAttribute(attr)
    if(id==='stack')assert.equal(end,'43007')
    else assert.ok(Number(end)>1000)
    await page.keyboard.press('Home')
    await wait(200)
    console.log(id,'fixed cells',count,'range',await head(),end)
  }
  async function byteAt(scope,index){
    const slot=scope.locator('.mem-row [data-cell-addr]').nth(index)
    await slot.waitFor({state:'attached'})
    return scope.locator('[data-addr="'+await slot.getAttribute('data-cell-addr')+'"]')
  }
  async function change(cell){
    await cell.waitFor()
    await wait(200)
    const original=await byteText(cell)
    const next=(parseInt(original,16)^1).toString(16).toUpperCase().padStart(2,'0')
    await cell.click()
    await page.keyboard.type(next,{delay:40})
    await wait(500)
    assert.equal(await byteText(cell),next)
    assert.ok(await cell.evaluate(el=>el.classList.contains('changed')))
    await cell.click()
    await page.keyboard.type(original)
    await wait(250)
    assert.equal(await byteText(cell),original)
  }
  try{
    assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:m.id})).status,204)
    if(folder==='ELW550TG'){
      await page.goto(base+'/debugger/?id='+m.id)
      await page.locator('.watch-more summary').last().click()
      await page.locator('.watch-more input[type=checkbox]').last().check()
      await wait(1000)
      await scroll('trace','.trace-row',1,page.locator('.trace-list'))
      assert.deepEqual(errors,[])
      return
    }
    await page.goto(base+'/emu/?id='+m.id)
    await page.waitForFunction(c=>document.querySelector('.stage')?.style.backgroundColor===c,color)
    console.log('background',folder,color)
    if(!full)return
    await page.goto(base+'/debugger/?id='+m.id)
    await scroll('Ram','.mem-row [data-cell-addr]',16)
    const addr=page.locator('#panel-Ram form input')
    await addr.fill('9188')
    await addr.press('Enter')
    await page.locator('#panel-Ram .hex-cell.marked[data-addr="37256"]').waitFor()
    const colors=await page.locator('#panel-Ram .hex-cell.marked').evaluateAll(inputs=>
      inputs.filter(el=>Number(el.dataset.addr)>=0x9188).sort((a,b)=>Number(a.dataset.addr)-Number(b.dataset.addr)).slice(0,6).map(el=>getComputedStyle(el).backgroundColor))
    const [blue,,green]=colors
    assert.notEqual(blue,green)
    assert.deepEqual(colors,[blue,blue,green,green,blue,blue])
    const marked=await page.locator('#panel-Ram .hex-cell.marked').count()
    assert.ok(marked>0&&marked<await page.locator('#panel-Ram .hex-cell[data-addr]').count())
    await addr.fill('9000')
    await addr.press('Enter')
    await change(await byteAt(page.locator('#panel-Ram'),10))
    // A second debugger must not revert a write when an untouched cell loses focus.
    const peer=await browser.newPage()
    try{
      await peer.goto(page.url())
      await peer.click('#tab-Ram')
      const cell=await byteAt(page.locator('#panel-Ram'),10)
      const selected=await cell.getAttribute('data-addr')
      const other=peer.locator('#panel-Ram [data-addr="'+selected+'"]')
      await other.click()
      const old=await other.inputValue()
      const next=old==='AA'?'55':'AA'
      await cell.click()
      await page.keyboard.type(next)
      await wait(750)
      await other.blur()
      await wait(500)
      assert.equal(await byteText(cell),next)
      await cell.click()
      await page.keyboard.type(old)
      await wait(300)
    }finally{await peer.close()}
    await scroll('Rom','.mem-row [data-cell-addr]',16)
    await change(await byteAt(page.locator('#panel-Rom'),40))
    await tab('watch')
    await page.locator('.cpu-controls button').first().click()
    const sp=page.locator('[aria-label="SP (HEX)"]')
    await sp.fill('A000')
    await sp.press('Enter')
    await wait(450)
    await page.locator('.watch-more summary').nth(1).click()
    const stack=page.locator('.watch-more .mem-view')
    await change(stack.locator('.hex-cell[data-addr="40960"]'))
    const range=page.locator('.watch-more input[type=number]').first()
    await range.selectText()
    await range.pressSequentially('2048',{delay:390})
    await range.press('Enter')
    await scroll('stack','.mem-row [data-cell-addr]',16,stack.locator('.virtual'))
    await scroll('code','.op-line',1)
    assert.deepEqual(errors,[])
  }finally{await page.close();await fetch(url,{method:'DELETE'})}
}
try{
  await run('ELW550TG')
  await run('fx-999CN CW II [FY528R]','rgb(58, 58, 58)',true)
  await run('fx-991CN X (VerF) [CY239FR]','rgb(77, 77, 77)',false)
}finally{await browser.close()}
