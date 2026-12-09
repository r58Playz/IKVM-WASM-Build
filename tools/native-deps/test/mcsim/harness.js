// harness.js - mcsim's deterministic input checks, run in the page (DevTools console, or a CDP evaluate):
//   await mcsimHarness()
// Synthetic DOM events in the order a browser dispatches them; the results come from the game thread's own view
// (mcsim_status), so they cover the whole path: main-thread capture -> SDL task queue -> SDL/GLFW -> the app.
// Pointer lock and fullscreen need real user activation and are not covered here.
async function mcsimHarness() {
  const sleep = ms => new Promise(r => setTimeout(r, ms));
  // read the game thread's state now, not the page's 250 ms snapshot
  const st = () => {
    const s = JSON.parse(UTF8ToString(Module._mcsim_status()));
    s.presented = Module._SDL_Emscripten_GetFrameCount();
    return s;
  };
  const text = () => UTF8ToString(Module._mcsim_text());
  const clipboard = () => UTF8ToString(Module._mcsim_clipboard());
  const key = (type, key, code, opts = {}) =>
    document.dispatchEvent(new KeyboardEvent(type, Object.assign({ key, code, bubbles: true, cancelable: true }, opts)));
  const results = {};
  const s0 = st();

  // typing: keydown/keyup pairs, text from keydown's key
  const t0 = text().length;
  for (const [k, c, o] of [['h', 'KeyH'], ['i', 'KeyI'], ['!', 'Digit1', { shiftKey: true }]]) {
    key('keydown', k, c, o || {});
    key('keyup', k, c, o || {});
  }
  await sleep(300);
  const s1 = st();
  results.typing = { pass: s1.keysDown - s0.keysDown === 3 && text().slice(t0) === 'hi!', text: text().slice(t0) };

  // Ctrl+V: the browser dispatches paste during the keydown; the key must reach the app after the paste
  key('keydown', 'Control', 'ControlLeft', { ctrlKey: true });
  key('keydown', 'v', 'KeyV', { ctrlKey: true });
  const pasted = 'pasted via harness ' + (Date.now() % 1000);
  const dt = new DataTransfer();
  dt.setData('text/plain', pasted);
  document.dispatchEvent(new ClipboardEvent('paste', { clipboardData: dt, bubbles: true }));
  key('keyup', 'v', 'KeyV', { ctrlKey: true });
  key('keyup', 'Control', 'ControlLeft');
  await sleep(400);
  results.paste = { pass: clipboard() === pasted, got: clipboard() };

  // Ctrl+C: the app copies; a shortcut types no text
  const t1 = text().length;
  key('keydown', 'Control', 'ControlLeft', { ctrlKey: true });
  key('keydown', 'c', 'KeyC', { ctrlKey: true });
  key('keyup', 'c', 'KeyC', { ctrlKey: true });
  key('keyup', 'Control', 'ControlLeft');
  await sleep(400);
  results.copy = { pass: /copied/.test(st().note) && text().length === t1, note: st().note };

  // wheel: up is positive
  const w0 = st().wheelY;
  const canvas = document.getElementById('canvas');
  canvas.dispatchEvent(new WheelEvent('wheel', { deltaY: -100, deltaMode: 0, bubbles: true, cancelable: true }));
  await sleep(200);
  results.wheel = { pass: st().wheelY - w0 > 0.5, delta: st().wheelY - w0 };

  // the page resizes the canvas's container: the framebuffer follows (ResizeObserver -> SDL -> GLFW/SDL event)
  const container = document.getElementById('container');
  const before = [container.style.width, container.style.height];
  container.style.width = '700px';
  container.style.height = '400px';
  await sleep(600);
  const s2 = st();
  results.resize = { pass: s2.winWidth === 700 && s2.winHeight === 400 && s2.width === canvas.width && s2.height === canvas.height,
                     window: [s2.winWidth, s2.winHeight], framebuffer: [s2.width, s2.height], canvas: [canvas.width, canvas.height] };
  container.style.width = before[0] || '854px';
  container.style.height = before[1] || '480px';
  await sleep(400);

  // every key that went down came up
  const s3 = st();
  results.balance = { pass: (s3.keysDown - s0.keysDown) === (s3.keysUp - s0.keysUp) };
  // frames keep coming
  results.frames = { pass: s3.frames > s0.frames && s3.presented > 0, fps: s3.fps };
  results.pass = Object.values(results).every(r => r.pass !== false);
  return results;
}
