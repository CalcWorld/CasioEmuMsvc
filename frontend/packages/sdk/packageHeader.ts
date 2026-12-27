// A .package begins with three Binary byte vectors (u64 little-endian
// length, then bytes), then an encryption version. Read only these small
// fields so selecting a protected package never requires first uploading
// its ROM, Flash and artwork. This is a UI hint; native import still parses
// and validates the entire archive before any model is written.
export async function packageNeedsPassword(file:Blob):Promise<boolean>{
  const maxSize=256*1024*1024 // existing native package import request limit
  if(file.size<29||file.size>maxSize)return false
  let offset=0
  async function bytes(count:number){
    if(offset+count>file.size)throw Error('Incomplete package header')
    const data=new Uint8Array(await file.slice(offset,offset+count).arrayBuffer())
    if(data.length!==count)throw Error('Incomplete package header')
    offset+=count
    return data
  }
  async function vector(expected?:number,nonempty=false){
    const value=new DataView((await bytes(8)).buffer)
    const size=value.getUint32(0,true)
    // A length with a nonzero high word cannot fit this import limit.
    if(value.getUint32(4,true)!==0||size>file.size-offset||
       (nonempty&&size===0)||(expected!==undefined&&size!==expected))
      throw Error('Invalid package vector')
    offset+=size
  }
  try{
    await vector(undefined,true) // ROM
    await vector() // Flash may be absent
    await vector(undefined,true) // Interface
    const mode=(await bytes(1))[0]
    if(mode!==1&&mode!==2)return false
    if(mode===2){
      await vector(16) // salt
      await vector(12) // nonce
      await vector(32) // authentication tag
    }
    return file.size>offset+4 // CRC plus serialized ModelInfo
  }catch{return false} // let the existing authoritative import report malformed packages
}
