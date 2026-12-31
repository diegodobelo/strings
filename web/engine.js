// Starts strings.wasm without any library. Loaded by the page and, before worklet.js, by the audio thread.
function startEngine(bytes) {
  const module = new WebAssembly.Module(bytes), imports = {};
  for (const i of WebAssembly.Module.imports(module)) (imports[i.module] ||= {})[i.name] = () => 0;   // clocks and files: never needed
  const e = new WebAssembly.Instance(module, imports).exports;
  if (e._initialize) e._initialize();
  let heap = null;
  const view = () => heap && heap.buffer === e.memory.buffer ? heap : (heap = new Float32Array(e.memory.buffer));
  return {
    e,
    text(p) { const b = new Uint8Array(e.memory.buffer); let s = ''; while (b[p]) s += String.fromCharCode(b[p++]); return s; },
    // Fills left and right, whose length is a multiple of 128.
    fill(l, r, volume) {
      for (let at = 0; at < l.length; at += 128) {
        const p = e.render(volume) >> 2, h = view();
        for (let i = 0; i < 128; ++i) { l[at + i] = h[p + 2 * i]; r[at + i] = h[p + 2 * i + 1]; }
      }
    },
    state() { const s = []; for (let i = 0; i < 6; ++i) s.push(e.fretOf(i), e.levelOf(i)); return s; },
  };
}
globalThis.startEngine = startEngine;                       // the audio thread keeps each file's names apart
