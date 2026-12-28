// Use an isolated service with generated CWII, 5800P, ePS, MultiView and ExamplePlugin.
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {base,models} from './debug-client.mjs'
assert.ok(process.env.EMU_URL)
const {chromium}=createRequire(import.meta.url)('playwright')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
const seen=new Set()
const expected='files variables hardware labels watch calls code rop points locks ropCompiler snapshots qr bitmap instance Rom Ram All PRam Flash Regs VRam Registers WRAM DRAM plugin-ExamplePlugin'.split(' ')
try{
  for(const folder of ['fixture-cwii','fixture-5800p','fixture-eps6009','fixture-font-t4x']){
    const model=models.find(m=>m.folder===folder)
    assert.equal(model?.state,'off',folder)
    const page=await browser.newPage({viewport:{width:1100,height:740}})
    page.setDefaultTimeout(5500)
    const errors=[]
    page.on('pageerror',e=>errors.push(e.message))
    assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:model.id})).status,204)
    try{
      await page.goto(base+'/debugger/?id='+model.id)
      const tab=id=>page.locator('#tab-'+id).click()
      await page.locator('#tab-instance').waitFor()
      const tabs=await page.locator('.debug-tabs [role=tab]').evaluateAll(nodes=>nodes.map(n=>n.id.slice(4)))
      console.log(folder,tabs.join(' '))
      for(const size of [13,7,21]){
        await tab('instance')
        await page.locator('#debug-font-size').selectOption(String(size))
        for(const id of tabs){
          await tab(id)
          const panel=page.locator('#panel-'+id)
          await panel.waitFor()
          if(id==='plugin-ExamplePlugin')await panel.locator('select').first().waitFor()
          if(id==='ropCompiler')await panel.locator('textarea').first().waitFor()
          const result=await panel.evaluate(el=>{
            const ratio=node=>node.getBoundingClientRect().height/node.offsetHeight
            const nodes=[...el.querySelectorAll('button,select,textarea,code,input,th,summary,.op-line,.mem-row')]
              .filter(n=>n.offsetHeight>=12 && n.getBoundingClientRect().height>0)
            return {scale:ratio(el),bad:nodes.filter(n=>Math.abs(ratio(n)-ratio(el))>.1).map(n=>n.tagName)}
          })
          assert.ok(Math.abs(result.scale-size/13)<.02,JSON.stringify({id,size,result}))
          assert.deepEqual(result.bad,[],JSON.stringify({id,size,result}))
          if(id==='snapshots' && folder==='fixture-cwii'){
            const row=panel.locator('.tree .row button[title]').first()
            if(size===13 && !(await row.count()))await panel.locator('form .primary').click()
            await row.waitFor()
            await row.evaluate(node=>node.dispatchEvent(new MouseEvent('contextmenu',{clientX:300,clientY:220,bubbles:true,cancelable:true})))
            const menu=panel.locator('.actions')
            await menu.waitFor()
            const rect=await menu.boundingBox()
            assert.ok(Math.abs(rect.x-300)<1&&Math.abs(rect.y-220)<1,JSON.stringify({size,rect}))
            await page.keyboard.press('Escape')
          }
          seen.add(id)
        }
        console.log('PASS',folder,size,tabs.length)
      }
      assert.deepEqual(errors,[])
    }finally{
      await page.close()
      await fetch(base+'/api/instances/'+model.id,{method:'DELETE'})
    }
  }
  assert.deepEqual(expected.filter(id=>!seen.has(id)),[])
  console.log('PASS all debugger tabs',seen.size)
}finally{await browser.close()}
