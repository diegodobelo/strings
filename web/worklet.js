// The audio thread. The page puts engine.js in front of this file.
registerProcessor('strings', class extends AudioWorkletProcessor {
  constructor(o) {
    super();
    this.engine = startEngine(o.processorOptions.bytes);
    this.blocks = 0; this.busy = 0;
    this.port.onmessage = m => { const [f, ...a] = m.data; const v = this.engine.e[f](...a); if (f === 'music') this.port.postMessage({ music: v }); };
    this.port.postMessage({ ready: true });
  }
  process(_, [out]) {
    const t = Date.now();
    this.engine.fill(out[0], out[1] || out[0], 0.8);
    this.busy += Date.now() - t;
    if (++this.blocks % 12 === 0) this.port.postMessage({ state: this.engine.state() });
    if (this.blocks === 750) { this.port.postMessage({ load: this.busy / 2000 }); this.blocks = this.busy = 0; }   // 2 seconds
    return true;
  }
});
