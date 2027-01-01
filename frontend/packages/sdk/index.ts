import { apiFetch, routes, wire, requestLimit, memoryWriteBlockCells, type IncomingPacket } from './protocol.ts'
export * from './protocol.ts'
export * from './code-map.ts'
import { localBackend, openConnection, type BinaryConnection } from './transport.ts'
export { transportReachable, watchConnectivity } from './transport.ts'
import { decode, encode } from '@msgpack/msgpack'

import type { Entry, Presentation, Model, Frame, CpuState, DebugCommand, DebugTools, LiveData, StreamArgs } from './protocol.ts'

export async function catalog(): Promise<{models: Entry[], selected: string, serviceId?: number, onlineModels?: boolean, modelTransfer?: boolean}> {
  const res = await apiFetch(routes.catalog)
  return res.json()
}
export const panelUrl = (id:string,revision?:string,online=true) => {
  if(localBackend)return localBackend.panel(id)
  const base=online?routes.instance(id):routes.catalog+'/'+encodeURIComponent(id)
  return base+'/panel'+(revision?'?v='+encodeURIComponent(revision):'')
}
export const modelPanelUrl = (m:Entry) => panelUrl(m.id,m.panelRevision,false)
export async function instances(): Promise<(Presentation & {id:string,modelId:string,online:boolean,state:Entry['state']})[]> {
  const res=await apiFetch(routes.instances)
  return (await res.json()).instances
}
export async function launchLocal(id:string) {
  await apiFetch(routes.launch,{method:'POST',body:id})
}
export async function restartInstance(id:string) {
  await apiFetch(routes.instance(id)+'/restart',{method:'POST'})
}
export async function restartService() {
  const response=await apiFetch(routes.service+'/restart',{method:'POST'})
  const {generation}=await response.json()
  const deadline=Date.now()+30000
  while(Date.now()<deadline){
    await new Promise(resolve=>setTimeout(resolve,350))
    try {
      const status=await apiFetch(routes.service,{cache:'no-store',signal:AbortSignal.timeout(2000)})
      if((await status.json()).generation!==generation)return
    } catch { /* The listener is being replaced. */ }
  }
  throw Error('Service restart timed out')
}
export async function restartServicePlugin(id:string) {
  await apiFetch(routes.plugins+'/'+encodeURIComponent(id)+'/restart',{method:'POST'})
}
export async function stopInstance(id:string) {
  const res=await apiFetch(routes.instance(id),{method:'DELETE'})
  return res.status===204
}
export async function onlineRequest(op:'models'|'status'|'login'|'logout'|'address'|'launch'|'refresh'|'cancel',body?:string) {
  const read=op==='status'||op==='models'
  const res=await apiFetch(routes.online(op),read?{}:{method:'POST',headers:{'X-CasioEmu-Local-Manager':'1'},body})
  return res.status===204?null:await res.json()
}
type Stream = {generation:number, packet:unknown[], receive:(data:unknown)=>void, fail:()=>void}
type Argument = string|number|boolean|null|Uint8Array|number[]

export class Client {
  private socket?: BinaryConnection
  private retry?: ReturnType<typeof setTimeout>
  private streaming?:boolean
  private generation=0
  private streams=new Map<number,Stream>()
  private requestId = 0
  private resetGeneration = 0
  private pending = new Map<number,(result?:CpuState)=>void>()
  onModel?: (model: Model) => void
  onFrame?: (frame: Frame) => void
  onDisconnect?: () => void

  connect(id: string) {
    this.close()
    const ws = this.socket = openConnection(id)
    ws.onmessage = ({ data }) => {
      const msg = (Array.isArray(data)?data:decode(data)) as IncomingPacket
      if (msg[0] === wire.model) {
        const [, version, name, source, face, keys, width, height, pitch, pixel, icons, board, defs, ink, features] = msg
        if (version !== wire.version) { this.close(); this.onDisconnect?.(); return }
        this.streaming=!!features?.subscriptions
        for(const stream of this.streams.values())this.start(stream)
        this.onModel?.({ name, source, face, keys, width, height, pitch, pixel, icons, board, panelSvg:features?.panelSvg, defs, ink, buzzer:!!features?.buzzer })
      } else if(msg[0] === wire.update){
        const [,id,generation,,error,value]=msg
        const stream=this.streams.get(id)
        if(stream && stream.generation===generation){
          if(error)stream.fail()
          else stream.receive(value)
        }
      } else if (msg[0] === wire.debug) {
        const [,id,error,paused,architecture,registers,data] = msg
        this.pending.get(id)?.({error,paused,architecture,registers,data})
      } else if (msg[0] === wire.frame) {
        const [, seq, paused, pixels, icons, held, resetId, revision=0] = msg
        this.onFrame?.({ seq, paused, pixels, icons, held, resetId, revision })
      }
    }
    ws.onclose = () => {
      this.streaming=undefined
      this.cancelRequests()
      this.onDisconnect?.()
      this.retry = setTimeout(() => this.connect(id), 1200)
    }
  }

  close() {
    this.streaming=undefined
    this.cancelRequests()
    clearTimeout(this.retry)
    if (this.socket) {
      this.socket.onclose = this.socket.onmessage = null
      this.socket.close()
      this.socket = undefined
    }
  }

  private start(stream:Stream){
    if(this.streaming)this.send(stream.packet)
    else stream.fail()
  }
  subscribe<K extends keyof LiveData>(name:K,hz:number,args:StreamArgs<K>,
    receive:(value:LiveData[K])=>void,fail:()=>void=()=>{}){
    let id=0
    while(this.streams.has(id))id++
    if(id>=wire.slots || !Number.isInteger(hz) || hz<1 || hz>wire.maxHz)throw RangeError('Invalid subscription')
    const generation=this.generation=(this.generation+1)>>>0
    const packet=[wire.subscribe,id,generation,hz,name,...args]
    if(encode(packet).length>wire.commandBytes)throw RangeError('Subscription too long')
    const stream:Stream={generation,packet,receive:value=>receive(value as LiveData[K]),fail}
    this.streams.set(id,stream)
    if(this.streaming!==undefined)this.start(stream)
    return ()=>{
      if(this.streams.get(id)!==stream)return
      this.streams.delete(id)
      if(this.streaming)this.send([wire.unsubscribe,id])
    }
  }

  private cancelRequests() {
    for (const finish of this.pending.values()) finish()
  }
  async tool<K extends keyof DebugTools>(op:K,...args:Argument[]):Promise<DebugTools[K]> {
    const reply=await this.request(['tool',op,...args])
    if (reply.error) throw Error(reply.error)
    return reply.data as DebugTools[K]
  }
  debug(...command:DebugCommand) { return this.request(command) }
  // The native writeBlock limit is per request, not per paste. Keep every
  // segment on the same connection and stop immediately on a failed block.
  async writeMemory(space:string,address:number,values:number[],active:()=>boolean){
    const socket=this.socket,reset=this.resetGeneration
    for(let i=0;i<values.length;i+=memoryWriteBlockCells){
      if(!socket||this.socket!==socket||socket.readyState!==1||this.resetGeneration!==reset||!active())throw Error('Debug request interrupted')
      const block=values.slice(i,i+memoryWriteBlockCells)
      if(await this.tool('writeBlock',space,address+i,block)!==block.length)throw Error('Incomplete memory write')
    }
  }
  async exportSnapshots(root:number,descendants:boolean){
    const size=await this.tool('snapshotExport',root,descendants)
    const bytes=new Uint8Array(size)
    for(let offset=0;offset<size;){
      const part=await this.tool('snapshotRead',offset)
      if(!part.length)throw Error('Empty snapshot block')
      bytes.set(part,offset)
      offset+=part.length
    }
    return bytes
  }
  async importSnapshots(bytes:Uint8Array){
    if(!bytes.length || bytes.length>128*1024*1024)throw Error('invalid')
    for(let i=0;i<bytes.length;i+=262144){
      const end=Math.min(bytes.length,i+262144)
      if(await this.tool('snapshotChunk',i,bytes.subarray(i,end))!==end)throw Error('Incomplete snapshot')
    }
    await this.tool('snapshotImport',bytes.length)
  }
  private request(command:Argument[]):Promise<CpuState> {
    return new Promise((resolve,reject)=>{
      if (this.socket?.readyState !== 1) return reject(Error('Disconnected'))
      if (this.pending.size>=wire.maxPending) return reject(Error('Too many pending debug requests'))
      const id = this.requestId = (this.requestId+1) >>> 0
      const op=command[0]==='tool'?String(command[1]):''
      const timer = setTimeout(()=>this.pending.get(id)?.(),op.startsWith('snapshot')?30000:5000)
      this.pending.set(id,result=>{
        clearTimeout(timer)
        this.pending.delete(id)
        if (result) resolve(result)
        else reject(Error('Debug request interrupted'))
      })
      const packet=encode([wire.debug,id,...command])
      const limit=requestLimit(op)
      if (packet.byteLength>limit) { this.pending.get(id)?.(); return }
      this.socket.send(packet)
    })
  }

  private send(message: unknown[]) {
    if (this.socket?.readyState === 1) this.socket.send(encode(message))
  }
  key(code: number, down: boolean) { this.send([wire.key, code, down]) }
  pause(paused: boolean) { this.send([wire.pause, paused]) }
  reset() { ++this.resetGeneration;this.send([wire.reset]) }
}
