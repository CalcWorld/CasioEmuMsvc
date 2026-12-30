// Plain, immutable presentation values. Identity is retained for cells whose
// value, edit draft and visual attributes have not changed.
export type MemoryCell={
  a:number,valid:boolean,v:number|undefined,marker:string|undefined,label:string|undefined,
  alternate:boolean|undefined,chosen:boolean,dim:boolean,changed:boolean,format:number,
  editing:string|undefined,sp:boolean,addr:string,title:string,text:string,character:string
}

export function memoryCellClasses(cell:MemoryCell){
  return {chosen:cell.chosen,dim:cell.dim,changed:cell.changed,pointer:cell.marker,marked:cell.label,alternate:cell.alternate,'stack-pointer':cell.sp}
}
