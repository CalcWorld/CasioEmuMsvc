// Run only against disposable model copies. The file fixture writes PRam.
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {base,models,connect,until} from './debug-client.mjs'
assert.ok(process.env.EMU_URL,'Set EMU_URL to a disposable test service')
const {chromium}=createRequire(import.meta.url)('playwright')
const browser=await chromium.launch({headless:true,executablePath:process.env.CHROMIUM})
async function check(m){
  const url=base+'/api/instances/'+m.id
  assert.equal(m.state,'off')
  assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:m.id})).status,204)
  const a=connect(m.id)
  const tool=async(...args)=>{
    const r=await a.debug('tool',...args)
    assert.equal(r.error,'',JSON.stringify(args))
    return r.data
  }
  const context=await browser.newContext({locale:'zh-CN',permissions:['clipboard-read','clipboard-write'],viewport:{width:850,height:680}})
  const page=await context.newPage(),errors=[]
  page.setDefaultTimeout(4500)
  page.on('pageerror',e=>errors.push(e.message))
  const el=q=>page.locator(q)
  const tab=key=>el('#tab-'+key).click()
  try{
    await until(()=>a.frame)
    const caps=await tool('caps')
    await page.goto(base+'/debugger/?id='+m.id)
    await el('#tab-calls').waitFor()
    for(const key of ['variables','bitmap','files'])assert.equal(await el('#tab-'+key).count(),Number(caps[key]))
    await tab('calls')
    const record=el('#panel-calls .primary')
    await record.click()
    await page.waitForFunction(()=>document.querySelector('#panel-calls input').disabled)
    a.send('reset')
    await el('#panel-calls .summary button').first().waitFor()
    await record.click()
    await page.waitForFunction(()=>!document.querySelector('#panel-calls input').disabled)
    await el('#panel-calls .summary button:last-child').first().click()
    await el('#panel-calls .detail button').first().click()
    await el('#panel-calls pre').waitFor()
    await el('#panel-calls .bar button').nth(1).click()
    await page.waitForFunction(()=>document.querySelector('#panel-calls .summary b:last-child')?.textContent.endsWith('· 0'))
    a.send('pause',true)
    await until(()=>a.frame[2])
    if(caps.variables){
      await tab('variables')
      await el('#panel-variables tbody tr').first().waitFor()
      const checks=el('#panel-variables input')
      for(const i of [0,1,3])await checks.nth(i).check()
      assert.equal(await el('#panel-variables thead th').count(),7)
      await el('#panel-variables .addr').first().click()
      await el('#panel-Ram .chosen').first().waitFor()
    }
    if(caps.bitmap){
      await tab('bitmap')
      const field=el('#panel-bitmap input').first()
      const canvas=el('#panel-bitmap canvas')
      const at=caps.trace?0x100:caps.spaces.find(s=>s[0]==='Ram')[1]+16
      await field.fill(at.toString(16))
      await field.press('Enter')
      const old=(await tool('bitmap',at,1))[0]
      try{
        await tool('poke','Ram',at,0xa1)
        assert.equal((await tool('bitmap',at,1))[0],0xa1)
        await page.waitForFunction(()=>{
          const c=document.querySelector('#panel-bitmap canvas')
          const data=c.getContext('2d').getImageData(0,0,8,1).data
          return Array.from({length:8},(_,i)=>+(data[4*i]===255)).join('')==='10100001'
        })
      }finally{await tool('poke','Ram',at,old)}
      const width=el('#panel-bitmap input[type=number]').nth(1)
      await width.fill('13')
      await width.press('Enter')
      await canvas.click({position:{x:10,y:10}})
      await page.keyboard.press('ArrowDown')
      assert.equal(parseInt(await field.inputValue(),16),at+1)
      assert.equal(await el('#panel-bitmap input').last().inputValue(),'5')
    }
    if(caps.files){
      const changes=new Map()
      async function write(at,bytes){
        const original=await tool('bitmap',at,bytes.length)
        for(const [i,v] of bytes.entries())if(original[i]!==v){
          changes.set(at+i,original[i])
          await tool('poke','PRam',at+i,v)
        }
      }
      try{
        await write(0x40060,[65,0])
        await write(0x4006c,[40,1,4,0,1,0,0,0])
        await write(0x40128,[66,0])
        await write(0x40134,[64,1,4,0,1,0,0,0])
        await write(0x40140,[67,0])
        await write(0x4014c,[32,0,0,0,3,0,0,0])
        await tab('files')
        for(const name of ['A/','B/','C'])await page.getByRole('button',{name,exact:true}).click()
        await el('#panel-files tbody button').last().getByText('✓').waitFor()
        assert.equal(await page.evaluate(()=>navigator.clipboard.readText()),'040160')
        await el('#panel-files .bar button').first().click()
        await page.getByRole('button',{name:'B/',exact:true}).waitFor()
        await el('#panel-files .addr').first().click()
        await el('#panel-PRam .chosen').first().waitFor()
      }finally{for(const [at,value] of changes)await tool('poke','PRam',at,value)}
    }
    assert.deepEqual(errors,[])
    assert.equal(await el('[role=alert]:visible').count(),0)
    console.log('PASS UI',m.folder)
  }finally{
    await context.close()
    a.ws.close()
    await fetch(url,{method:'DELETE'})
  }
}
try{
  for(const m of models)if(process.argv.length===2 || process.argv.slice(2).includes(m.folder))await check(m)
}finally{await browser.close()}
