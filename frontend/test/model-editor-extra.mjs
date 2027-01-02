// Native smoke harness sets EMU_URL and generates fixture-browser.
// For a real WASM build: node frontend/test/model-editor-extra.mjs <site> <generated-model-folder>
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {resolve,sep} from 'node:path'

const {chromium}=createRequire(import.meta.url)(process.env.PLAYWRIGHT||'playwright')
const [site,modelFolder]=process.argv.slice(2)
assert((site&&modelFolder)||process.env.EMU_URL,'Use the native smoke harness or supply a WASM site and fixture')
const wasm=!!site, base=wasm?'http://localhost/standalone/':process.env.EMU_URL
const origin=new URL(base)
assert.equal(origin.hostname,wasm?'localhost':'127.0.0.1')
const known=['cycles_per_second','timer1_source_hz','timer_cycle_divisor','ice_timer_scheduling',
  'limit_spd','is_unpacked_nibbles','ti_dram_banks','port_b_input_mask','port_b_input_value','port_c_input_mask','port_c_input_value']
// Headless Chromium has no OS input-method panel. Exercise both an actual
// reduced mobile viewport through CDP and the resizes-visual geometry of an
// offset visual viewport, then send real touch contacts to the popup.
async function keyboardMenuScroll(page,context,row,key,add,menu,act){
  const cdp=await context.newCDPSession(page)
  const metrics=height=>cdp.send('Emulation.setDeviceMetricsOverride',{width:390,height,mobile:true,deviceScaleFactor:1,screenWidth:390,screenHeight:844})
  const snapshot=()=>page.evaluate(()=>{
    const list=document.querySelector('.extra-options'), input=document.activeElement
    const view=visualViewport
    return {page:scrollY,viewY:view.offsetTop,viewH:view.height,focused:input?.getAttribute('role')==='combobox',
      value:input?.value,rect:input?.getBoundingClientRect().toJSON(),list:list?.getBoundingClientRect().toJSON(),
      scroll:list?.scrollTop,max:list?list.scrollHeight-list.clientHeight:0}
  })
  const swipe=async(x,y,dy)=>{
    await cdp.send('Input.dispatchTouchEvent',{type:'touchStart',touchPoints:[{x,y}]})
    for(let i=1;i<=6;i++)await cdp.send('Input.dispatchTouchEvent',{type:'touchMove',touchPoints:[{x,y:y+dy*i/6}]})
    await cdp.send('Input.dispatchTouchEvent',{type:'touchEnd',touchPoints:[]})
  }
  async function anchor(y){
    await key(0).evaluate((element,top)=>scrollBy(0,element.getBoundingClientRect().top-top),y)
    if(!await menu.isVisible())await act(key(0))
    await menu.waitFor()
    await page.waitForFunction(()=>{
      const list=document.querySelector('.extra-options'),view=visualViewport
      const r=list?.getBoundingClientRect()
      return r&&r.height>30&&r.top>=view.offsetTop-1&&r.bottom<=view.offsetTop+view.height+1
    })
  }
  async function drag(above,clipped=false,gutter=false,boundary=false,verifyNative=false){
    // Set only the test's initial condition. The browser supplies all
    // movement; the test never changes scrollTop during or after a swipe.
    await menu.evaluate((element,edge)=>element.scrollTop=edge?element.scrollHeight:0,boundary)
    const before=await snapshot(),box=before.list
    assert(before.focused&&before.max>0)
    assert.equal(above,box.bottom<=before.rect.top+1,JSON.stringify(before))
    if(clipped)assert(box.height<240)
    const x=gutter?box.right-3:box.x+box.width/2
    const y=box.bottom-12,dy=-Math.min(verifyNative?70:110,box.height-25)
    // With a synthetic CDP gesture the browser may settle immediately after
    // touchend, particularly with a resized layout viewport. Instead of
    // assuming physical fling velocity, verify the browser takes ownership
    // (pointercancel) and the popup is a genuine native scrolling region.
    if(verifyNative)await menu.evaluate(element=>{
      window.__menuRelease=null
      window.__menuNativeCancel=false
      element.addEventListener('pointercancel',()=>{window.__menuNativeCancel=true},{once:true,passive:true})
      element.addEventListener('touchend',()=>{window.__menuRelease=element.scrollTop},{once:true,passive:true})
    })
    await swipe(x,y,dy)
    if(!boundary)await page.waitForFunction(()=>document.querySelector('.extra-options')?.scrollTop>0)
    if(verifyNative){
      const release=await page.evaluate(()=>window.__menuRelease)
      assert.equal(typeof release,'number','touchend did not reach the popup')
      assert.equal(await page.evaluate(()=>window.__menuNativeCancel),true,'browser did not take ownership of scrolling')
      assert.deepEqual(await menu.evaluate(el=>{
        const style=getComputedStyle(el)
        return [style.touchAction,style.overflowY,style.overscrollBehaviorY]
      }),['pan-y','auto','contain'])
      console.log('PASS native touch scroll ownership:',release)
    }
    // Let any native fling finish before asserting its final extent and
    // starting the next gesture, including the boundary check.
    await menu.evaluate(element=>new Promise(done=>{
      let last=element.scrollTop,stable=0
      function frame(){
        const top=element.scrollTop
        stable=top===last?stable+1:0
        last=top
        if(stable>=10)done()
        else requestAnimationFrame(frame)
      }
      requestAnimationFrame(frame)
    }))
    const after=await snapshot()
    assert(after.list&&after.focused,'drag closed the menu or lost the input focus')
    assert.equal(after.value,before.value,'drag selected a key')
    assert.equal(after.page,before.page,'gesture escaped to the document')
    assert.equal(after.viewY,before.viewY,'gesture panned the visual viewport')
    if(boundary)assert.equal(after.scroll,before.scroll)
    else assert(after.scroll>before.scroll)
  }
  try{
    // Leave space to move the first row to either edge of the visible area.
    for(let i=0;i<8;i++)await act(add)
    await act(key(0))
    await metrics(410)
    await anchor(340)
    await drag(true,false,false,false,true)
    await drag(true,false,true,true)
    await anchor(105)
    await drag(false)
    // Also exercise a visual-only resize and nonzero offset (e.g. a
    // browser without layout resizing) while retaining the real hit-tested DOM.
    await metrics(844)
    await page.evaluate(()=>{
      Object.defineProperty(visualViewport,'height',{value:205,configurable:true})
      Object.defineProperty(visualViewport,'offsetTop',{value:260,configurable:true})
      visualViewport.dispatchEvent(new Event('resize'))
    })
    await anchor(370)
    await drag(true,true,true,false,true)
    const oldPage=await page.evaluate(()=>scrollY)
    await swipe(365,350,100)
    await page.waitForFunction(y=>scrollY!==y,oldPage)
    assert.equal(await menu.count(),0,'outside gesture did not dismiss popup')
    await page.evaluate(()=>{
      delete visualViewport.height
      delete visualViewport.offsetTop
      visualViewport.dispatchEvent(new Event('resize'))
    })
    // A real tap on an option still selects it with the reduced viewport.
    await metrics(410)
    await act(key(1))
    await key(1).fill('cycles')
    await act(menu.getByRole('option',{name:'cycles_per_second'}))
    assert.equal(await key(1).inputValue(),'cycles_per_second')
    assert.equal(await key(1).evaluate(e=>e===document.activeElement),true)
  }finally{
    await page.evaluate(()=>{
      delete visualViewport.height
      delete visualViewport.offsetTop
      visualViewport.dispatchEvent(new Event('resize'))
    })
    await metrics(844)
    await cdp.detach()
    while(await row.count()>1)await act(row.last().getByRole('button'))
  }
}

const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
try {
  for(const touch of [false,true]){
    const context=await browser.newContext({locale:'en-US',hasTouch:touch,isMobile:touch,
      viewport:touch?{width:390,height:844}:{width:1250,height:950}})
    try {
      await context.route('**/*',route=>{
        const url=new URL(route.request().url())
        if(url.protocol==='blob:')return route.continue()
        if(url.origin!==origin.origin)return route.abort()
        if(wasm){
          const file=resolve(site,decodeURIComponent(url.pathname.slice('/standalone/'.length))||'index.html')
          assert(file.startsWith(resolve(site)+sep))
          return route.fulfill({path:file})
        }
        if(url.pathname==='/api/startup/update')return route.fulfill({status:204})
        return route.continue()
      })
      await context.addInitScript(()=>{
        const d=new Date()
        localStorage.setItem('casioemu.startup.license.day',[d.getFullYear(),d.getMonth()+1,d.getDate()].map(n=>String(n).padStart(2,'0')).join('-'))
        window.__editorWrites=0;window.__editorReplies=[]
        const OriginalWorker=Worker
        window.Worker=class extends OriginalWorker {
          constructor(...args){
            super(...args)
            this.editorCalls=new Map()
            this.addEventListener('message',({data})=>{
              if(this.editorCalls.has(data.id)){
                window.__editorReplies.push({action:this.editorCalls.get(data.id),...data})
                this.editorCalls.delete(data.id)
              }
            })
          }
          postMessage(data,...rest){
            if(data.op==='manage' && ['save','editor'].includes(data.args[1])){
              this.editorCalls.set(data.id,data.args[1])
              if(data.args[1]==='save')window.__editorWrites++
            }
            return super.postMessage(data,...rest)
          }
        }
      })
      const page=await context.newPage()
      page.setDefaultTimeout(10000)
      const errors=[];page.on('pageerror',error=>errors.push(error.message))
      let writes=0
      page.on('request',r=>{if(r.method()==='PUT'&&new URL(r.url()).pathname.startsWith('/api/local/editor/'))writes++})
      const countWrites=()=>wasm?page.evaluate(()=>window.__editorWrites):Promise.resolve(writes)
      const act=locator=>touch?locator.tap():locator.click()
      await page.goto(base)
      const viewport=page.locator('meta[name="viewport"]')
      const homeViewport='width=device-width, initial-scale=1, interactive-widget=resizes-visual'
      const editorViewport=homeViewport.replace('resizes-visual','resizes-content')
      const expectViewport=content=>page.waitForFunction(expected=>document.querySelector('meta[name="viewport"]')?.content===expected,content)
      assert.equal(await viewport.getAttribute('content'),homeViewport)
      if(wasm){
        await act(page.locator('button.package-picker'))
        const [chooser]=await Promise.all([page.waitForEvent('filechooser'),
          act(page.getByRole('button',{name:'Import model folder',exact:true}))])
        await chooser.setFiles(resolve(modelFolder))
      }
      const card=wasm?page.locator('.cards article').first():page.locator('.cards article').filter({has:page.locator('.folder').filter({hasText:/^fixture-browser$/})})
      const openEditor=async()=>{
        await act(card.locator('.model-options'))
        await act(card.locator('[data-editor-open]'))
        const summary=page.getByText('Extra parameters',{exact:true})
        await summary.waitFor()
        assert.equal(await viewport.getAttribute('content'),editorViewport,'editor must resize its layout viewport')
        await act(summary)
      }
      await openEditor()
      const row=page.locator('.extra-row'), key=i=>row.nth(i).locator('input').first(),
        value=i=>row.nth(i).locator('input').last()
      const add=page.getByRole('button',{name:/Add parameter/}), save=page.locator('button.save')
      const menu=page.getByRole('listbox',{name:'Parameter name'})
      const error=page.locator('.extra-key-error')
      assert.equal(await row.count(),0)
      const advanced=page.getByText('Advanced settings',{exact:true})
      await act(advanced)
      const number=page.locator('.editor-details input[type=number]').first()
      const originalNumber=await number.inputValue()
      await number.fill('')
      await page.locator('.editor-alert').waitFor()
      assert.equal(await save.isDisabled(),true)
      await number.fill(originalNumber)
      await page.locator('.editor-alert').waitFor({state:'detached'})
      await act(advanced)
      await act(add)
      // Do not punish a blank row, even if the user focuses and leaves it
      // without editing; the old UI showed a global error immediately.
      assert.equal(await page.locator('.editor-alert').count(),0,'untouched new row showed an error at the top')
      assert.equal(await error.count(),0)
      const previousHeight=(await row.first().boundingBox()).height
      const previousScroll=await page.evaluate(()=>document.documentElement.scrollHeight)
      await act(key(0))
      await menu.waitFor()
      assert.equal(await key(0).getAttribute('role'),'combobox')
      assert.deepEqual(await menu.getByRole('option').allTextContents(),known)
      const bounds=await menu.boundingBox()
      const view=await page.evaluate(()=>({x:visualViewport.offsetLeft,y:visualViewport.offsetTop,w:visualViewport.width,h:visualViewport.height}))
      assert(bounds.x>=view.x&&bounds.x+bounds.width<=view.x+view.w+1&&
        bounds.y>=view.y&&bounds.y+bounds.height<=view.y+view.h+1,JSON.stringify({bounds,view}))
      assert.equal((await row.first().boundingBox()).height,previousHeight)
      assert.equal(await page.evaluate(()=>document.documentElement.scrollHeight),previousScroll)
      // The bounded popup is scrollable by a real touch swipe and the
      // input's keyboard focus can traverse every item without leaving it.
      if(touch){
        await keyboardMenuScroll(page,context,row,key,add,menu,act)
      }else {
        await menu.hover()
        await page.mouse.wheel(0,90)
        await page.waitForFunction(()=>document.querySelector('.extra-options')?.scrollTop>0)
        await key(0).press('ArrowDown')
        assert.equal(await menu.getByRole('option',{name:known[0]}).getAttribute('aria-selected'),'true')
        await key(0).press('ArrowUp')
        assert.equal(await menu.getByRole('option',{name:known.at(-1)}).getAttribute('aria-selected'),'true')
        await key(0).press('Escape')
        assert.equal(await menu.count(),0)
        await act(key(0))
      }
      await act(value(0))
      assert.equal(await error.count(),0)
      assert.equal(await menu.count(),0)
      const noWrite=await countWrites()
      await act(page.getByRole('tab',{name:'Keys',exact:true}))
      await act(save)
      await error.waitFor()
      assert.equal(await page.getByRole('tab',{name:'General',exact:true}).getAttribute('aria-selected'),'true')
      assert.equal(await key(0).getAttribute('aria-invalid'),'true')
      assert.equal(await page.locator('.editor-alert').count(),0)
      assert.equal(await countWrites(),noWrite,'invalid save reached the backend')
      // Search via the actual editable input, choose by keyboard or touchscreen.
      await key(0).fill('cycles')
      await menu.waitFor()
      assert.deepEqual(await menu.getByRole('option').allTextContents(),['cycles_per_second'])
      if(touch)await act(menu.getByRole('option',{name:'cycles_per_second'}))
      else {
        await key(0).press('ArrowUp')
        assert.equal(await menu.getByRole('option').getAttribute('aria-selected'),'true')
        await key(0).press('Enter')
      }
      assert.equal(await key(0).inputValue(),'cycles_per_second')
      assert.equal(await menu.count(),0)
      assert.equal(await error.count(),0)
      await value(0).fill('100000')
      await act(add)
      await act(key(1))
      await menu.waitFor()
      assert.deepEqual(await menu.getByRole('option').allTextContents(),known.slice(1))
      await key(1).press('Escape')
      assert.equal(await menu.count(),0)
      assert.equal(await key(1).inputValue(),'')
      await key(1).fill('cycles_per_second')
      assert.equal(await error.count(),0,'duplicate flagged during initial typing')
      await act(value(1))
      assert.equal(await key(1).getAttribute('aria-invalid'),'true')
      assert.equal(await page.locator('.editor-alert').count(),0)
      await key(1).fill('')
      await act(value(1))
      assert.equal(await key(1).getAttribute('aria-invalid'),'true')
      // Send a real Chromium composition sequence. Arrow navigation while
      // composing must not select a suggestion, destroy focus or commit text.
      const cdp=await context.newCDPSession(page)
      await key(1).focus()
      await cdp.send('Input.imeSetComposition',{text:'自定',selectionStart:2,selectionEnd:2})
      assert.equal(await menu.count(),0)
      await key(1).dispatchEvent('keydown',{key:'ArrowDown',isComposing:true})
      assert.equal(await key(1).inputValue(),'自定')
      assert.equal(await key(1).evaluate(e=>e===document.activeElement),true)
      await cdp.send('Input.insertText',{text:'自定义参数'})
      await cdp.detach()
      assert.equal(await key(1).inputValue(),'自定义参数')
      await key(1).press('Enter')
      assert.equal(await error.count(),0)
      await value(1).fill('opaque custom')
      // A third empty name with an actual value edit reports only after blur;
      // removing it restores the valid form without affecting the other rows.
      await act(add)
      await value(2).fill('not a key')
      await act(value(1))
      assert.equal(await key(2).getAttribute('aria-invalid'),'true')
      await act(row.nth(2).getByRole('button'))
      assert.equal(await row.count(),2)
      assert.equal(await error.count(),0)
      await act(save)
      await save.filter({hasText:/^Saved$/}).waitFor()
      assert.equal(await countWrites(),noWrite+1)
      if(wasm){
        const saved=await page.evaluate(()=>window.__editorReplies.findLast(r=>r.action==='save')?.result)
        assert.deepEqual(saved.knownExtraKeys,known)
        assert.deepEqual(new Map(saved.extra),new Map([['cycles_per_second','100000'],['自定义参数','opaque custom']]))
      }else{
        const catalog=await (await context.request.get(base+'/api/local/models')).json()
        const id=catalog.models.find(m=>m.folder==='fixture-browser').id
        const reply=await (await context.request.get(base+'/api/local/editor/'+id)).json()
        assert.deepEqual(reply.knownExtraKeys,known)
        assert.deepEqual(new Map(reply.extra),new Map([['cycles_per_second','100000'],['自定义参数','opaque custom']]))
      }
      const back=()=>act(page.locator('button.editor-back'))
      await back()
      await page.locator('.launcher').waitFor()
      await expectViewport(homeViewport)
      await page.reload()
      await openEditor()
      assert.deepEqual(new Map(await row.evaluateAll(rows=>rows.map(r=>[...r.querySelectorAll('input')].map(i=>i.value)))),
        new Map([['cycles_per_second','100000'],['自定义参数','opaque custom']]))
      // Selecting an existing unknown name never changes it simply by
      // opening and closing the suggestions; compare the two real inputs.
      const n=await key(0).inputValue()==='自定义参数'?0:1
      await act(key(n));await key(n).press('Escape')
      assert.equal(await key(n).inputValue(),'自定义参数')
      // Reload the actual source JSON with a dirty draft, keep the original
      // user confirmation and restore a persisted value and the core list.
      await value(n).fill('discard this')
      await act(page.locator('#model-editor-tab-options'))
      await act(page.locator('.reload-json'))
      await act(page.locator('.editor-dialog[open] button.primary'))
      await page.waitForFunction(i=>document.querySelectorAll('.extra-row')[i]?.querySelectorAll('input')[1]?.value==='opaque custom' &&
        document.querySelector('button.save')?.disabled,n)
      assert.equal(await value(n).inputValue(),'opaque custom')
      await act(page.getByText('Extra parameters',{exact:true}))
      // Restore the native fixture before the next viewport; WASM gets a new
      // isolated browser context and IndexedDB on each iteration.
      while(await row.count())await act(row.first().getByRole('button'))
      await act(save)
      await save.filter({hasText:/^Saved$/}).waitFor()
      assert.equal(await row.count(),0)
      // Browser history and a direct reload of an editor URL must restore or
      // apply the same policy, without changing any other viewport directive.
      await page.goBack()
      await page.locator('.launcher').waitFor()
      await expectViewport(homeViewport)
      await page.goForward()
      await page.locator('.model-editor').waitFor()
      await expectViewport(editorViewport)
      await page.reload()
      await page.locator('.model-editor').waitFor()
      await expectViewport(editorViewport)
      await back()
      await page.locator('.launcher').waitFor()
      await expectViewport(homeViewport)
      assert.deepEqual(errors,[])
      console.log('PASS '+(wasm?'real WASM':'real native HTTP')+' '+(touch?'touch':'desktop')+': inline validation, core suggestions, search/navigation, composition, unknown key persistence and reload')
    }finally{await context.close()}
  }
}finally{await browser.close()}
