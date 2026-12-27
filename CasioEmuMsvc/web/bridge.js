// The response belongs to the core until the next call. Copy before transferring.
Module["exchange"] = (channel, packet) => {
  const ptr = Module.ccall("casioemu_core_exchange", "number",
    ["number", "array", "number"], [channel, packet, packet.byteLength]);
  return Module.HEAPU8.slice(ptr, ptr + Module._casioemu_core_exchange_size());
};
