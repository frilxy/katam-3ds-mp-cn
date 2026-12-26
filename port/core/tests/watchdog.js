// Ends a test that is stuck inside the game and prints where: a loop in WebAssembly never
// returns to JavaScript, so another thread has to look.
'use strict';
const { Worker, isMainThread, workerData } = require('worker_threads');
if (isMainThread) {
    const beat = new Int32Array(new SharedArrayBuffer(8));
    let started = false;
    module.exports = (frame) => {
        if (!started) { started = true; new Worker(__filename, { workerData: beat }).unref(); }
        beat[0]++; beat[1] = frame;
    };
} else {
    const { Session } = require('inspector');
    let last = -1, still = 0;
    setInterval(() => {
        if (workerData[0] !== last) { last = workerData[0]; still = 0; return; }
        if (++still < 10) return;
        const s = new Session();
        s.connectToMainThread();
        s.on('Debugger.paused', (m) => {
            const stack = m.params.callFrames.map((c) => c.functionName).slice(0, 12).join(' < ');
            require('fs').writeSync(1, 'FAIL stuck in the game after call ' + workerData[1] + ': ' + stack + '\n');
            process.kill(process.pid, 'SIGKILL');
        });
        s.post('Debugger.enable');
        s.post('Debugger.pause');
        still = -1000;
    }, 1000);
}
