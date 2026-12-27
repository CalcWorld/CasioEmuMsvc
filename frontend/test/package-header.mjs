import assert from 'node:assert/strict'
import test from 'node:test'
import {packageNeedsPassword} from '../packages/sdk/packageHeader.ts'
const word=n=>{const b=new Uint8Array(8);new DataView(b.buffer).setBigUint64(0,BigInt(n),true);return b}
const vector=data=>[word(data.length),data]
const packageFile=(mode,size=10)=>new Blob([
  ...vector(new Uint8Array(size)),...vector(new Uint8Array(0)),...vector(new Uint8Array(2)),
  new Uint8Array([mode]),...(mode===2?[...vector(new Uint8Array(16)),...vector(new Uint8Array(12)),...vector(new Uint8Array(32))]:[]),
  new Uint8Array(4),new Uint8Array([1])
])
test('encrypted versions can request a password without reading file contents',async()=>{
  for(const mode of [1,2]){
    const file=packageFile(mode,15*1024*1024)
    let reads=0,bytesRead=0
    const slice=file.slice.bind(file)
    file.slice=(start,end)=>{reads++;bytesRead+=end-start;return slice(start,end)}
    assert.equal(await packageNeedsPassword(file),true)
    assert.equal(reads,mode===1?4:7)
    assert.equal(bytesRead,mode===1?25:49)
  }
})
test('plain, unknown, truncated and oversized archives go to the native importer',async()=>{
  for(const mode of [0,3,255])assert.equal(await packageNeedsPassword(packageFile(mode)),false)
  const protectedFile=packageFile(2)
  for(const length of [0,8,23,25,protectedFile.size-5,protectedFile.size-1])
    assert.equal(await packageNeedsPassword(protectedFile.slice(0,length)),false)
  assert.equal(await packageNeedsPassword(new Blob([word(1n<<32n),new Uint8Array(64)])),false)
  assert.equal(await packageNeedsPassword({size:256*1024*1024+1,slice:protectedFile.slice.bind(protectedFile)}),false)
  const failed=packageFile(2)
  failed.slice=()=>{throw Error('provider failed')}
  assert.equal(await packageNeedsPassword(failed),false)
})
