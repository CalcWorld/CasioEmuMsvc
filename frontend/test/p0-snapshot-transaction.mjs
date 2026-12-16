// Real native service and WebSocket protocol; run only on isolated model copies.
import assert from 'node:assert/strict'
import fs from 'node:fs'
import path from 'node:path'
import {setTimeout as delay} from 'node:timers/promises'
import {base,models,connect,until} from './debug-client.mjs'

const dir=process.env.CASIOEMU_TEST_MODEL_DIR
const fault=process.env.CASIOEMU_TEST_SNAPSHOT_FAULT
const trace=process.env.CASIOEMU_TEST_SNAPSHOT_TRACE
assert.ok(dir && fault && trace && process.env.EMU_URL)

async function check(model){
  const target=base+'/api/instances/'+model.id
  const modelPath=path.join(dir,model.folder)
  const file=path.join(modelPath,'snapshots.snapshot')
  let client
  const readDisk=()=>fs.existsSync(file) ? fs.readFileSync(file) : undefined
  const staging=()=>fs.readdirSync(modelPath).filter(name=>name.startsWith('.casioemu-snapshot-') || name==='snapshots.snapshot.tmp')
  async function start(){
    assert.equal((await fetch(base+'/api/local/launch',{method:'POST',body:model.id})).status,204,'model worker start')
    client=connect(model.id)
    await until(()=>client.frame)
    client.send('pause',true)
    await until(()=>client.frame[2])
  }
  async function stop(){
    client?.ws.close()
    client=undefined
    await fetch(target,{method:'DELETE'})
    for(let i=0;i<160;i++){
      const r=await (await fetch(base+'/api/local/models')).json()
      if(r.models.find(n=>n.id===model.id).state==='off')return
      await delay(25)
    }
    throw Error('model worker did not stop')
  }
  const req=(...q)=>client.debug('tool',...q)
  async function tool(...q){
    const r=await req(...q)
    assert.equal(r.error,'',q[0]+': '+r.error)
    return r.data
  }
  const tree=()=>tool('snapshots')
  const save=(parent,label)=>tool('snapshotSave',parent,label)

  async function inject(stage,op){
    fs.writeFileSync(trace,'')
    fs.writeFileSync(fault,stage)
    try {
      const result=await op()
      assert.ok(result.error,stage+' failure was not returned')
      assert.ok(fs.readFileSync(trace,'utf8').split('\n').includes(stage),stage+' syscall was not injected')
      assert.equal(result.paused,true)
    } finally {
      fs.rmSync(fault,{force:true})
    }
  }
  async function rollback(stage,op){
    const oldTree=await tree(),oldDisk=readDisk()
    await inject(stage,op)
    assert.deepEqual(await tree(),oldTree,stage+' was published in memory')
    assert.deepEqual(readDisk(),oldDisk,stage+' changed the committed file')
    assert.deepEqual(staging(),[],stage+' left a temporary snapshot')
  }
  async function archive(id){
    const size=await tool('snapshotExport',id,true)
    const bytes=new Uint8Array(size)
    for(let i=0;i<size;i+=262144)bytes.set(await tool('snapshotRead',i),i)
    return bytes
  }
  async function upload(bytes){
    for(let i=0;i<bytes.length;i+=8192)await tool('snapshotChunk',i,bytes.subarray(i,i+8192))
  }

  assert.equal(model.state,'off')
  await start()
  try{
    assert.deepEqual(await tree(),[])
    assert.equal(readDisk(),undefined)
    if(process.env.CASIOEMU_TEST_SNAPSHOT_BASELINE==='1'){
      await inject('rename',()=>req('snapshotSave',0,'must not appear'))
      assert.equal(readDisk(),undefined)
      const leaked=await tree()
      assert.deepEqual(leaked.map(n=>[n[0],n[2]]),[[1,'must not appear']])
      assert.equal(await save(0,'retry'),2)
      console.log('BASELINE CONFIRMED',model.folder,'failed rename published ID 1, retry consumed ID 2')
      return
    }

    // First-file write failure cannot fabricate an empty autosave or consume ID 1.
    await rollback('write',()=>req('snapshotSave',0,'x'.repeat(850)))
    fs.writeFileSync(file,Buffer.alloc(0))
    assert.ok((await req('snapshotSave',0,'refuse zero-byte file')).error)
    assert.deepEqual(await tree(),[])
    assert.equal(readDisk().length,0)
    fs.unlinkSync(file)
    const root=await save(0,'root')
    assert.equal(root,1)
    const preview=await tool('snapshotPreview',root)
    assert.deepEqual(Array.from(preview.subarray(0,4)),[76,67,68,1])
    assert.equal(preview.length,client.frame[3].length+client.frame[4].length+4)

    // Buffered close failure on an existing tree is atomic.
    await rollback('close',()=>req('snapshotSave',root,'failed child'))
    const child=await save(root,'child')
    assert.equal(child,2)
    let list=await tree()
    assert.deepEqual(list.map(n=>[n[0],n[1],n[2]]),[[1,0,'root'],[2,1,'child']])

    // Real firmware state restore; only RAM on the isolated copy is written.
    const caps=await tool('caps')
    const [space,address]=caps.spaces.find(([type])=>type==='Ram'||type==='WRAM')
    const peek=async()=>(await tool('memory',space,address+16,1)).data[0]
    const old=await peek()
    await tool('poke',space,address+16,old^1)
    assert.equal(await peek(),old^1)
    await tool('snapshotLoad',child)
    assert.equal(await peek(),old)

    const fileBefore=readDisk()
    await rollback('rename',()=>req('snapshotDelete',root))
    const bundled=await archive(root)
    await upload(bundled)
    await rollback('rename',()=>req('snapshotImport',bundled.length))
    assert.deepEqual(readDisk(),fileBefore)
    await upload(bundled)
    await tool('snapshotImport',bundled.length)
    list=await tree()
    assert.deepEqual(list.map(n=>[n[0],n[1],n[2]]),[[1,0,'root'],[2,1,'child'],[3,0,'root'],[4,3,'child']])
    assert.equal((await tool('snapshotPreview',4)).length,preview.length)

    // The running tree must not overwrite an external corrupt version.
    const committed=readDisk()
    const corrupt=Buffer.from(committed)
    corrupt[0]^=0xff
    fs.writeFileSync(file,corrupt)
    for(const [op,args] of [['snapshotSave',[0,'new']],['snapshotDelete',[1]]]){
      const r=await req(op,...args)
      assert.ok(r.error,op+" accepted a corrupt autosave")
      assert.deepEqual(readDisk(),corrupt)
      assert.deepEqual(await tree(),list)
    }
    await upload(bundled)
    assert.ok((await req('snapshotImport',bundled.length)).error,'import accepted a corrupt autosave')
    assert.deepEqual(readDisk(),corrupt)
    assert.deepEqual(await tree(),list)
    fs.writeFileSync(file,committed)

    await stop()
    // A valid-looking file with a corrupted compressed payload is rejected on
    // fresh load, not published as an empty (or partly valid) tree.
    const brokenPayload=Buffer.from(committed)
    const labelSize=brokenPayload.readUInt32LE(24)
    const compressedSizeOffset=16+4+4+4+labelSize+8+8
    const compressedSize=Number(brokenPayload.readBigUInt64LE(compressedSizeOffset))
    assert.ok(compressedSize>4,'test file needs a compressed payload')
    brokenPayload[compressedSizeOffset+8+compressedSize-1]^=0xff
    fs.writeFileSync(file,brokenPayload)
    await start()
    assert.ok((await req('snapshots')).error,'damaged compressed snapshot loaded')
    assert.ok((await req('snapshotSave',0,'still corrupt')).error,'damaged file overwritten after restart')
    assert.deepEqual(readDisk(),brokenPayload)
    fs.writeFileSync(file,committed)
    assert.deepEqual(await tree(),list)
    assert.deepEqual(readDisk(),committed)
    await tool('snapshotLoad',4)
    await tool('snapshotDelete',3)
    await tool('snapshotDelete',1)
    assert.deepEqual(await tree(),[])
    assert.equal(readDisk().length,16)

    // A clean restart reads the committed empty tree and exposes no orphan.
    await stop()
    await start()
    assert.deepEqual(await tree(),[])
    assert.equal(await save(0,'after restart'),1)
    console.log('PASS snapshot atomic write/close/rename, rollback, retry, import/delete and restart:',model.folder)
  } finally {
    fs.rmSync(fault,{force:true})
    await stop()
  }
}
assert.ok(models.length)
for(const model of models) await check(model)
