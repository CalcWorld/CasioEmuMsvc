// Exercised by diagnostic_details_smoke.py against an owned synthetic worker.
import assert from 'node:assert/strict'
import { encode, decode } from '@msgpack/msgpack'
import { setTimeout as delay } from 'node:timers/promises'

const [base, id, raw] = process.argv.slice(2)
const expected = JSON.parse(raw)
assert.equal(new URL(base).hostname, '127.0.0.1')
assert.match(id, /^\d+$/)

const socket = new WebSocket(base.replace(/^http/, 'ws') + '/ws?id=' + id)
const packets = []
socket.binaryType = 'arraybuffer'
socket.onmessage = event => packets.push(decode(new Uint8Array(event.data)))
async function packet(type, id) {
  for (let i = 0; i < 250; ++i) {
    const result = packets.find(p => p[0] === type && p[1] === id)
    if (result) return result
    await delay(20)
  }
  assert.fail('Missing ' + type + ' packet ' + id)
}
const send = (...args) => socket.send(encode(args))
try {
  for (let i = 0; i < 250 && socket.readyState === WebSocket.CONNECTING; ++i)
    await delay(20)
  assert.equal(socket.readyState, WebSocket.OPEN)
  send('debug', 1, 'tool', 'plugins')
  const tabs = (await packet('debug', 1))[6]
  assert.ok(tabs.some(t => t.id === 'SampleError'))
  assert.ok(tabs.some(t => t.id === 'ActionError'))
  assert.equal(tabs.find(t => t.id === 'TickError').failure, 'tick: ' + expected.TickError)
  assert.equal(tabs.find(t => t.id === 'EventError').failure, 'event: ' + expected.EventError)

  send('subscribe', 1, 1, 10, 'plugin', 'SampleError', 'bad')
  const sample = await packet('update', 1)
  assert.equal(sample[4], '')
  assert.deepEqual(sample[5], {$error: expected.SampleError})
  send('unsubscribe', 1)
  send('subscribe', 2, 1, 10, 'plugin', 'SampleError', 'good')
  assert.deepEqual((await packet('update', 2))[5], {value: 'sample recovered'})
  send('unsubscribe', 2)

  send('debug', 2, 'tool', 'plugin', 'ActionError', '{"action":"fail"}')
  const action = await packet('debug', 2)
  assert.equal(action[2], '')
  assert.deepEqual(action[6], {error: expected.ActionError})
  send('debug', 3, 'tool', 'plugin', 'ActionError', '{"action":"good"}')
  assert.deepEqual((await packet('debug', 3))[6], {value: 'action recovered'})

  send('subscribe', 3, 1, 10, 'plugin', 'InvalidSample', 'bad')
  assert.deepEqual((await packet('update', 3))[5], {$error: 'Invalid plugin sample'})
  send('unsubscribe', 3)

  send('subscribe', 4, 1, 10, 'plugin', 'MalformedSample', 'bad')
  const malformed = (await packet('update', 4))[5].$error
  assert.match(malformed, /parse_error/)
  send('unsubscribe', 4)
  // Return the actual original library exception, independent of its version.
  console.log(JSON.stringify({malformed}))
} finally {
  socket.close()
}
