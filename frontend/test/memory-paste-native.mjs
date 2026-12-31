// Run against a private native server using debugger_parity_fixtures.py.
// Tests real WebSocket memory writes from an actual Chromium clipboard; no
// production model, memory or file is used.
import assert from 'node:assert/strict'
import {createRequire} from 'node:module'
import {decode} from '@msgpack/msgpack'
import {base,models,connect,until} from './debug-client.mjs'
assert.ok(process.env.EMU_URL)
const {chromium}=createRequire(import.meta.url)('playwright')
const browser=await chromium.launch({executablePath:process.env.CHROMIUM})
const wait=ms=>new Promise(resolve=>setTimeout(resolve,ms))
try{
  for(const [folder,spaces] of [
    ['fixture-browser',[['Ram',8,0x100,512],['Rom',8,0x2000,65539]]],
    ['fixture-eps-flash',[['Ram',8,0xa0,512],['Flash',8,0x100,512]]],
    ['fixture-t4x',[['WRAM',4,0x80,256],['DRAM',8,0x100,256]]]
  ]){
    const model=models.find(m=>m.folder===folder&&m.state==='off')
    assert.ok(model,folder)
    const context=await browser.newContext({locale:'en-US',viewport:{width:1100,height:740},hasTouch:true})
    await context.grantPermissions(['clipboard-read','clipboard-write'],{origin:base})
    const page=await context.newPage(),el=q=>page.locator(q),packets=[],errors=[]
    page.on('pageerror',e=>errors.push(e.message))
    page.on('websocket',s=>s.on('framesent',f=>{
      if(Buffer.isBuffer(f.payload))packets.push(decode(f.payload))
    }))
    page.setDefaultTimeout(10000)
    let client,started=false
    try{
      assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:model.id})).status,204)
      started=true;client=connect(model.id);await until(()=>client.frame)
      client.send('pause',true);await until(()=>client.frame[2])
      const caps=(await client.debug('tool','caps')).data
      async function read(space,address,size){
        const bytes=[]
        for(let i=0;i<size;i+=4096){
          const reply=await client.debug('tool','memory',space,address+i,Math.min(4096,size-i))
          assert.equal(reply.error,'');bytes.push(...reply.data.data)
        }
        return bytes
      }
      const paste=async values=>{
        await page.evaluate(text=>navigator.clipboard.writeText(text),values)
        await page.keyboard.press('Control+v')
      }
      await page.goto(base+'/emu/#?id='+model.id+'&debug=docked');await el('.maximize').waitFor()
      await el('.maximize').click()
      for(const [space,bits,offset,count] of spaces){
        const spec=caps.spaces.find(s=>s[0]===space);assert.equal(spec[3],bits)
        const address=spec[1]+offset,panel=el('#panel-'+space)
        const go=async a=>{
          const choice=el('.tab-picker:not(.dock-picker) select').filter({has:el('option[value="'+space+'"]')}).first()
          await choice.selectOption(space)
          const field=panel.locator('form input').first()
          await field.fill(a.toString(16));await field.press('Enter')
          const cell=panel.locator('[data-addr="'+a+'"]')
          await page.waitForFunction(([space,a])=>{
            const n=document.querySelector('#panel-'+space+' [data-addr="'+a+'"]')
            return !!(n instanceof HTMLInputElement?n.value:n?.textContent)
          },[space,a])
          await cell.tap()
        }
        const old=await read(space,address,count)
        if(folder==='fixture-browser'&&space==='Ram'){
          await go(address)
          const input=panel.locator('input.hex-cell:focus'),node=await input.elementHandle()
          const waitByte=(a,value)=>page.waitForFunction(([a,v])=>{
            const n=document.querySelector('#panel-Ram [data-addr="'+a+'"]')
            return (n instanceof HTMLInputElement?n.value:n?.textContent)===v
          },[a,value.toString(16).toUpperCase().padStart(2,'0')])
          const first=old[0]^0x77,second=old[0]^0x66,neighbor=old[1]^0x55
          const before=packets.length
          const poke=async(a,v)=>assert.equal((await client.debug('tool','poke',space,a,v)).error,'')
          await poke(address,first);await waitByte(address,first)
          assert.deepEqual(await input.evaluate(n=>[n.selectionStart,n.selectionEnd]),[0,2])
          assert.equal(await node.evaluate(n=>n===document.activeElement),true)
          await page.keyboard.type('F')
          await poke(address,second);await poke(address+1,neighbor)
          await waitByte(address+1,neighbor)
          assert.equal(await input.inputValue(),'F')
          await page.keyboard.press('Escape');await waitByte(address,second)
          assert.deepEqual(packets.slice(before).filter(p=>p[3]==='poke'||p[3]==='writeBlock'),[])
          await node.dispose()
          await poke(address,old[0]);await poke(address+1,old[1]);await waitByte(address,old[0])
          await go(address)
          const preview=panel.locator('.preview select').first()
          await preview.selectOption('Uint32')
          for(let i=0;i<4;i++)assert.equal(await panel.locator('[data-addr="'+(address+i)+'"]').evaluate(n=>n.classList.contains('previewed')),true)
          await preview.selectOption('Uint8');await page.keyboard.press('Escape')
          console.log('PASS native live clean selection, draft ownership and exact Uint32 range')
        }
        const values=old.map(value=>value^((1<<bits)-1))
        const fmt=values=>values.map(v=>v.toString(16).padStart(bits/4,'0')).join(' ')
        await go(address)
        const input=panel.locator('input.hex-cell:focus'),node=await input.elementHandle()
        // A trailing incomplete byte is ignored, not zero-padded.
        const before=packets.length
        await paste(fmt(values)+(bits===8?' F':''))
        const blocks=()=>packets.slice(before).filter(p=>p[3]==='writeBlock')
        const expectedBlocks=Math.ceil(values.length/65536)
        for(let i=0;i<200&&blocks().length!==expectedBlocks;i++)await wait(30)
        assert.equal(blocks().length,expectedBlocks)
        let at=address
        for(const p of blocks()){
          assert.equal(p[4],space);assert.equal(p[5],at);at+=p[6].length
        }
        assert.deepEqual(blocks().flatMap(p=>p[6]),values)
        for(let i=0;i<120;i++){
          if((await read(space,address+count-1,1))[0]===values[count-1])break
          await wait(25)
        }
        assert.deepEqual(await read(space,address,count),values)
        if(address+count<spec[1]+spec[2]){
          await page.waitForFunction(a=>document.activeElement?.dataset.addr===String(a),address+count)
          assert.equal(await node.evaluate(n=>n===document.activeElement),true)
        }
        await node.dispose()
        await page.waitForFunction(space=>document.querySelector('#panel-'+space)?.getAttribute('aria-busy')==='false',space)
        // Restore the generated fixture through the same real UI.
        await go(address);await paste(fmt(old))
        for(let i=0;i<120;i++){
          if((await read(space,address+count-1,1))[0]===old[count-1])break
          await wait(25)
        }
        assert.deepEqual(await read(space,address,count),old)
        console.log('PASS native paste '+folder+' '+space+' '+bits+'-bit '+count+' cells across '+expectedBlocks+' block(s), readback and restore')
      }
      assert.deepEqual(errors,[])
    }finally{
      client?.ws.close()
      await context.close()
      if(started){
        assert.equal((await fetch(base+'/api/instances/'+model.id,{method:'DELETE'})).status,204)
        for(let i=0;i<100;i++){
          const catalog=(await(await fetch(base+'/api/local/models')).json()).models
          if(catalog.find(m=>m.id===model.id)?.state==='off')break
          await wait(40)
        }
      }
    }
  }
}finally{await browser.close()}
