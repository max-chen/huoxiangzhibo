// Unit tests of our content script with a mocked DOM. NOT a real browser/live test.
const assert = require('node:assert/strict');
const fs = require('node:fs');
const vm = require('node:vm');
const crypto = require('node:crypto');
class Element {
  constructor(kind, text = '') {this.kind = kind; this.textContent = text; this.parentElement = null; this.children = [];}
  matches(selector) {if (selector === '[') throw new Error('invalid selector'); return this.kind === 'content' && selector.includes('content-with-emoji');}
  closest(selector) {
    if (selector === '[') throw new Error('invalid selector');
    if (selector.includes('___item')) return this.kind === 'row' ? this : this.parentElement?.closest(selector);
    return this.matches(selector) ? this : this.parentElement?.closest(selector);
  }
  querySelectorAll(selector) {
    if (selector === '[') throw new Error('invalid selector');
    return this.children.flatMap(child => [...(child.matches(selector) ? [child] : []), ...child.querySelectorAll(selector)]);
  }
  querySelector(selector) {
    if (selector === '[') throw new Error('invalid selector');
    if (this.kind === 'row' && (selector.includes('username') || selector.includes('nickname'))) return this.user;
    return this.querySelectorAll(selector)[0] || null;
  }
  append(child) {this.children.push(child); child.parentElement = this;}
}
const root = new Element('root');
function row(content, username = '测试观众：') {
  const container = new Element('row'), node = new Element('content', content);
  container.user = new Element('user', username); container.append(node); root.append(container); return node;
}
const history = row('历史评论，不应发送');
const config = {enabled: true, roomId: '123', token: 'test-token'};
const calls = [];
let mutation, storageListener, statusListener, disconnected = 0;
const document = {documentElement: root, visibilityState: 'visible', querySelector: s => root.querySelector(s), querySelectorAll: s => root.querySelectorAll(s)};
const context = vm.createContext({Element, document, location: {pathname: '/123', href: 'https://live.douyin.com/123'},
  crypto: {randomUUID: crypto.randomUUID}, WeakMap, Set, Array, console,
  setInterval: () => 1, clearInterval() {},
  MutationObserver: class {
    constructor(callback) {mutation = callback;}
    observe() {}
    disconnect() {disconnected++;}
  },
  chrome: {
    runtime: {sendMessage: async message => {calls.push(message); return {ok: true};}, onMessage: {addListener: callback => {statusListener = callback;}}},
    storage: {local: {get: async () => ({config})}, onChanged: {addListener: callback => {storageListener = callback;}}},
  },
});
const settle = async () => {await new Promise(resolve => setImmediate(resolve)); await new Promise(resolve => setImmediate(resolve));};
(async () => {
  vm.runInContext(fs.readFileSync('browser_extension/xiaopi_douyin/content.js', 'utf8'), context);
  await settle();
  assert.equal(calls.filter(x => x.action === 'ingest').length, 0, 'existing history must not be sent');
  assert.equal(calls.filter(x => x.action === 'source').length, 1, 'heartbeat is not a comment');
  mutation([{target: history, addedNodes: []}]); await settle();
  assert.equal(calls.filter(x => x.action === 'ingest').length, 0, 'repeated DOM mutations must not replay history');
  const incoming = row('新评论');
  mutation([{target: incoming.parentElement, addedNodes: [incoming]}]); await settle();
  const messages = calls.filter(x => x.action === 'ingest');
  assert.equal(messages.length, 1);
  assert.equal(messages[0].body.username, '测试观众');
  assert.equal(messages[0].body.content, '新评论');
  assert.equal(messages[0].body.room_url, 'https://live.douyin.com/123');
  mutation([{target: incoming, addedNodes: []}]); await settle();
  assert.equal(calls.filter(x => x.action === 'ingest').length, 1, 'same node/text must be deduplicated');
  incoming.textContent = '虚拟列表复用了同一节点';
  mutation([{target: incoming, addedNodes: []}]); await settle();
  assert.equal(calls.filter(x => x.action === 'ingest').length, 2, 'virtualized node new content must be sent');
  storageListener({config: {newValue: {...config, enabled: false}}}, 'local');
  let status;
  statusListener({action: 'capture_status'}, {}, value => {status = value;});
  assert.equal(status.enabled, false);
  assert.ok(disconnected > 0);
  storageListener({config: {newValue: {...config, messageSelector: '['}}}, 'local');
  statusListener({action: 'capture_status'}, {}, value => {status = value;});
  assert.equal(status.enabled, false);
  assert.equal(status.matchedNodes, 0);
  assert.ok(status.error.includes('选择器无效'));
  console.log('Content-script unit checks passed (mock DOM, not livestream verification).');
})().catch(error => {console.error(error); process.exitCode = 1;});
