// Plain, immutable presentation values. Identity is retained for cells whose
// value, edit draft and visual attributes have not changed.
export type MemoryCell={
  a:number,valid:boolean,v:number|undefined,marker:string|undefined,label:string|undefined,
  alternate:boolean|undefined,chosen:boolean,previewed:boolean,dim:boolean,changed:boolean,format:number,
  editing:string|undefined,sp:boolean,addr:string,title:string,text:string,character:string
}

export function memoryCellClasses(cell:MemoryCell){
  return {chosen:cell.chosen,previewed:cell.previewed,dim:cell.dim,changed:cell.changed,pointer:cell.marker,marked:cell.label,alternate:cell.alternate,'stack-pointer':cell.sp}
}

export function parseHexCells(text:string,digits:number,available:number):number[]|undefined {
  const value=text.replace(/\s+/g,'')
  if(!/^[0-9a-f]*$/i.test(value))return
  const count=Math.max(0,Math.min(available,Math.floor(value.length/digits)))
  return Array.from({length:count},(_,i)=>Number.parseInt(value.slice(i*digits,(i+1)*digits),16))
}
