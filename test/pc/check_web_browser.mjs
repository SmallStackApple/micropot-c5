/** Runtime/keyboard smoke checks against serve_web_review.py, never hardware. */
import { spawn } from 'node:child_process';
import fs from 'node:fs';
import path from 'node:path';
import assert from 'node:assert/strict';

const base = process.argv[2] || 'http://127.0.0.1:8086';
assert.equal(new URL(base).hostname, '127.0.0.1', 'Use isolated local fixtures');
const chrome = process.env.CHROME_PATH || 'C:/Program Files/Google/Chrome/Application/chrome.exe';
const profile = path.resolve('.taste-skill/chrome-runtime');
const shots = path.resolve('.taste-skill/shots/runtime');
fs.mkdirSync(shots, { recursive: true });
const child = spawn(chrome, ['--headless=new', '--no-first-run', '--no-default-browser-check', '--remote-debugging-port=0', `--user-data-dir=${profile}`, 'about:blank'], { stdio: ['ignore', 'ignore', 'pipe'] });
let ws;
try {
  const endpoint = await new Promise((resolve, reject) => {
    const timer = setTimeout(() => reject(new Error('Chrome startup timed out')), 15000);
    let text = '';
    child.stderr.on('data', chunk => { text += chunk; const match = /DevTools listening on (ws:\/\/\S+)/.exec(text); if (match) { clearTimeout(timer); resolve(match[1]); } });
    child.once('error', error => { clearTimeout(timer); reject(error); });
  });
  ws = new WebSocket(endpoint);
  await new Promise((resolve, reject) => { ws.onopen = resolve; ws.onerror = reject; });
  let sequence = 0;
  const pending = new Map();
  const errors = [];
  ws.onmessage = event => {
    const message = JSON.parse(String(event.data));
    if (message.id) { const item = pending.get(message.id); if (item) { pending.delete(message.id); clearTimeout(item.timer); message.error ? item.reject(new Error(message.error.message)) : item.resolve(message.result); } }
    if (message.method === 'Runtime.exceptionThrown') errors.push(message.params.exceptionDetails.exception?.description || message.params.exceptionDetails.text);
    if (message.method === 'Network.responseReceived' && message.params.response.status >= 400) errors.push(`${message.params.response.status} ${message.params.response.url}`);
  };
  const send = (method, params = {}, sessionId) => new Promise((resolve, reject) => {
    const id = ++sequence;
    const timer = setTimeout(() => { pending.delete(id); reject(new Error(`CDP timeout: ${method}`)); }, 20000);
    pending.set(id, { resolve, reject, timer });
    ws.send(JSON.stringify({ id, method, params, sessionId }));
  });
  const { targetId } = await send('Target.createTarget', { url: 'about:blank' });
  const { sessionId } = await send('Target.attachToTarget', { targetId, flatten: true });
  const S = (method, params) => send(method, params, sessionId);
  const evaluate = async expression => {
    const result = await S('Runtime.evaluate', { expression, awaitPromise: true, returnByValue: true });
    if (result.exceptionDetails) throw new Error(result.exceptionDetails.exception?.description || result.exceptionDetails.text);
    return result.result.value;
  };
  const wait = async expression => {
    const result = await evaluate(`new Promise((resolve, reject) => { const start = performance.now(); const check = () => { if (document.body && (${expression})) resolve(true); else if (performance.now() - start > 12000) reject(new Error('Condition timed out')); else setTimeout(check, 50); }; check(); })`);
    assert.equal(result, true);
  };
  const click = async text => {
    assert.equal(await evaluate(`(() => { const element = [...document.querySelectorAll('button,a')].find(e => (e.textContent.trim() === ${JSON.stringify(text)} || e.querySelector('strong')?.textContent.trim() === ${JSON.stringify(text)}) && e.getClientRects().length); if (!element) return false; element.click(); return true; })()`), true, `Control: ${text}`);
  };
  const overflow = async label => {
    const result = await evaluate(`(() => { const width = document.documentElement.clientWidth; return { overflow: document.documentElement.scrollWidth > width, spills: [...document.querySelectorAll('body *')].filter(e => e.getBoundingClientRect().right > width + 1 && !e.closest('.table-scroll')).slice(0, 12).map(e => ({ tag: e.tagName, class: e.className, right: e.getBoundingClientRect().right, width: e.getBoundingClientRect().width })) }; })()`);
    if (result.overflow) console.log(await evaluate(`JSON.stringify({width:innerWidth,client:document.documentElement.clientWidth,scroll:document.documentElement.scrollWidth,items:[...document.querySelectorAll('body *')].filter(e=>e.getBoundingClientRect().right > document.documentElement.clientWidth+0.5).slice(0,20).map(e=>({tag:e.tagName,class:String(e.className),right:e.getBoundingClientRect().right,overflow:getComputedStyle(e).overflowX,transform:getComputedStyle(e).transform}))})`));
    assert.equal(result.overflow, false, `Document overflow: ${label}: ${JSON.stringify(result.spills)}`);
  };
  const shot = async label => { const { data } = await S('Page.captureScreenshot', { format: 'png', captureBeyondViewport: false }); fs.writeFileSync(path.join(shots, label + '.png'), Buffer.from(data, 'base64')); };
  const key = async (key, modifiers = 0) => { await S('Input.dispatchKeyEvent', { type: 'keyDown', key, modifiers }); await S('Input.dispatchKeyEvent', { type: 'keyUp', key, modifiers }); };
  await S('Page.enable'); await S('Runtime.enable'); await S('Network.enable');
  const routes = [['overview', '/', '蜜罐设备运维控制台'], ['running', '/devices/lab-linux', '性能趋势'], ['logs', '/devices/lab-linux/logs', '事件日志'], ['slots', '/devices/lab-linux/slots', '地址槽位'], ['settings', '/devices/lab-linux/settings', '日志采集']];
  for (const width of [1440, 1024, 820, 768, 390, 320]) {
    await S('Emulation.setDeviceMetricsOverride', { width, height: width < 600 ? 844 : 900, deviceScaleFactor: 1, mobile: width < 600 });
    for (const [name, route, text] of routes) {
      await S('Page.navigate', { url: base + route });
      await evaluate('new Promise(resolve => { if (document.readyState === "complete") resolve(true); else window.addEventListener("load", () => resolve(true), { once: true }); })');
      await wait(`document.body.innerText.includes(${JSON.stringify(text)})`);
      await evaluate('document.fonts.ready.then(() => true)');
      if (name === 'running') await wait(`document.querySelector('.recharts-surface') !== null`);
      if (name === 'logs') await wait(`document.querySelector('.events-table') !== null`);
      await evaluate('new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(() => resolve(true))))');
      await overflow(`${width} ${name}`);
      await shot(`${width}-${name}`);
      if (width === 320 && name === 'overview') {
        await key('Tab');
        assert.equal(await evaluate(`document.activeElement?.classList.contains('skip-link')`), true, 'Skip link is first');
        await evaluate(`document.querySelector('.mobile-menu').click()`);
        await wait(`document.querySelector('.sidebar.is-open') !== null`);
        assert.equal(await evaluate(`document.querySelector('.workspace').hasAttribute('inert')`), true, 'Background inert');
        await key('Escape');
        await wait(`document.querySelector('.sidebar.is-open') === null`);
        assert.equal(await evaluate(`document.querySelector('.workspace').hasAttribute('inert')`), false);
        await click('添加设备');
        await wait(`document.querySelector('dialog[open]') !== null`);
        assert.equal(await evaluate(`(() => { const dialog = document.querySelector('dialog'); return dialog.scrollWidth <= dialog.clientWidth; })()`), true, 'Dialog fits');
        await shot('320-add-device');
        await key('Escape');
      }
      if (width === 390 && name === 'running') {
        await click('读取任务快照');
        await wait(`document.querySelector('dialog[open] table') !== null`);
        await shot('390-tasks');
        await key('Escape');
      }
      if (width === 320 && name === 'logs') {
        await evaluate(`document.querySelector('.events-table button').click()`);
        await wait(`document.querySelector('dialog[open] pre') !== null`);
        await overflow('320 log details');
        await shot('320-log-details');
        await key('Escape');
      }
    }
    console.log(`PASS ${width}px: overview, running chart, logs, slots, settings`);
  }
  await S('Emulation.setEmulatedMedia', { features: [{ name: 'prefers-reduced-motion', value: 'reduce' }] });
  await S('Page.navigate', { url: base + '/' });
  await wait(`document.querySelector('.overview-heading') !== null`);
  assert.equal(await evaluate(`getComputedStyle(document.querySelector('.overview-hero')).opacity`), '1');
  assert.deepEqual(errors, [], 'Browser request/runtime errors');
  console.log('PASS keyboard, mobile menu, dialogs, task snapshot, reduced motion; no browser errors');
} finally {
  ws?.close();
  child.kill();
}
