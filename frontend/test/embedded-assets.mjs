// Test a native build without webroot. Pass its CMake-generated dist to compare every file.
import assert from 'node:assert/strict'
import {createHash} from 'node:crypto'
import {readFileSync, readdirSync} from 'node:fs'
import {request} from 'node:http'
import {join,relative} from 'node:path'
import {gunzipSync} from 'node:zlib'

const base=process.env.EMU_URL || 'http://127.0.0.1:8796'
const dist=process.argv[2]
function read(path,encoding,method='GET',etag) {
  const headers={}
  if (encoding) headers['Accept-Encoding']=encoding
  if (etag) headers['If-None-Match']=etag
  return new Promise((resolve,reject)=>{
    request(base+path,{method,headers},res=>{
      const buffers=[]
      res.on('data',chunk=>buffers.push(chunk))
      res.on('error',reject)
      res.on('end',()=>resolve({status:res.statusCode,headers:res.headers,body:Buffer.concat(buffers)}))
    }).on('error',reject).end()
  })
}
const index=await read('/')
assert.equal(index.status,200)
const paths=dist ? readdirSync(dist,{recursive:true,withFileTypes:true}).filter(d=>d.isFile())
  .map(d=>relative(dist,join(d.parentPath,d.name)).replaceAll('\\','/')) :
  ['index.html',...Array.from(index.body.toString().matchAll(/(?:href|src)="\/(assets\/[^"]+)"/g),m=>m[1])]
assert.ok(paths.length>1)
for (const file of paths) {
  const path='/'+file
  const plain=await read(path,'identity')
  const gzip=await read(path,'br, GZip')
  assert.equal(plain.headers['content-encoding'],undefined)
  assert.equal(gzip.headers['content-encoding'],'gzip',path)
  assert.equal(gzip.headers['content-type'],plain.headers['content-type'])
  assert.deepEqual(gunzipSync(gzip.body),plain.body,path)
  if (dist) assert.deepEqual(plain.body,readFileSync(join(dist,file)),path)
  for(const [encoding,res] of [['identity',plain],['gzip',gzip]]) {
    assert.equal(res.status,200,path)
    const tag='"'+createHash('sha256').update(res.body).digest('hex')+'"'
    assert.equal(res.headers.etag,tag)
    assert.equal(res.headers.vary,'Accept-Encoding')
    assert.equal(Number(res.headers['content-length']),res.body.length)
    const head=await read(path,encoding,'HEAD')
    assert.equal(head.body.length,0)
    assert.equal(head.headers['content-length'],res.headers['content-length'])
    for(const method of ['GET','HEAD']) {
      const cached=await read(path,encoding,method,'W/'+tag)
      assert.equal(cached.status,304)
      assert.equal(cached.headers.vary,'Accept-Encoding')
      assert.equal(cached.body.length,0)
    }
  }
  assert.equal((await read(path,'gzip','GET',plain.headers.etag)).status,200)
}
for(const path of ['/emu/','/debugger/','/index.html'])
  assert.deepEqual((await read(path)).body,index.body)
for(const value of ['gzip;q=0, *;q=1','identity;q=1, gzip;q=0.5','br'])
  assert.deepEqual((await read('/',value)).body,index.body,value)
assert.equal((await read('/','*')).headers['content-encoding'],'gzip')
assert.equal((await read('/','identity;q=0, gzip;q=0')).status,406)
assert.equal((await read('/missing.js','gzip')).status,404)
console.log('PASS embedded frontend,',paths.length,'files, gzip/identity, HEAD, ETags, 304 and routes')
