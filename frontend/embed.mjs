import {readdirSync, readFileSync, writeFileSync} from 'node:fs'
import {join,relative} from 'node:path'
import {createHash} from 'node:crypto'
import {gzipSync} from 'node:zlib'

const [root, output] = process.argv.slice(2)
const files = readdirSync(root, {recursive:true, withFileTypes:true})
  .filter(entry => entry.isFile())
  .map(entry => relative(root,join(entry.parentPath,entry.name)).replaceAll('\\','/'))
  .sort()
if (!files.includes('index.html')) throw Error('Missing frontend entry point')
const hash = bytes => createHash('sha256').update(bytes).digest('hex')
const rows = []
const code = []
let total = 0, packed = 0
for (const [i, path] of files.entries()) {
  const data = readFileSync(join(root,path))
  const gzip = gzipSync(data,{level:9})
  total += data.length
  packed += gzip.length
  // Numeric arrays avoid compiler limits on large string literals.
  code.push('static constexpr unsigned char data'+i+'[] = {')
  for (let p=0;p<gzip.length;p+=32) code.push(gzip.subarray(p,p+32).join(',')+',')
  code.push('};')
  rows.push('  {'+JSON.stringify(path)+',data'+i+','+data.length+',"'+hash(data)+'","'+hash(gzip)+'"},')
}
code.push('static constexpr FrontendAsset assets[] = {', ...rows, '};','')
writeFileSync(output,code.join('\n'))
console.log('Embedded',files.length,'files:',total,'bytes ->',packed,'gzip bytes')
