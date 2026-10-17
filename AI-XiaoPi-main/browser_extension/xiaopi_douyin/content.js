/* DOM-only capture: no Cookie access, private API, websocket interception or old-message replay. */
(() => {
  const DEFAULT_CONTENT = '[class*="webcast-chatroom___content-with-emoji"], [data-e2e="chat-message-text"]';
  const DEFAULT_ROW = '[class*="webcast-chatroom___item"], [data-e2e="chat-message"]';
  const DEFAULT_USER = '[class*="webcast-chatroom___username"], [class*="webcast-chatroom___nickname"], [data-e2e="chat-message-username"]';
  let config, observer, heartbeat, seen = new WeakMap(), pending = [], sending = false, generation = 0;
  let sent = 0, dropped = 0, error = '';
  const currentRoom = () => /^\/(\d+)\/?$/.exec(location.pathname)?.[1];
  const text = node => (node?.textContent || '').trim();
  function extract(node) {
    const row = node.closest(config.rowSelector || DEFAULT_ROW) || node.parentElement;
    const username = text(row?.querySelector(config.usernameSelector || DEFAULT_USER)).replace(/[:：]\s*$/, '') || '观众';
    const content = text(node);
    return {username, content};
  }
  async function pump() {
    if (sending) return;
    sending = true;
    const run = generation;
    try {
      while (pending.length && run === generation) {
        const body = pending.shift();
        try {
          const result = await chrome.runtime.sendMessage({action: 'ingest', body});
          if (run !== generation) break;
          if (result?.ok) {sent++; error = '';}
          else {dropped++; error = result?.error || '发送失败';}
        } catch (e) {if (run === generation) {dropped++; error = e.message;}}
      }
    } finally {
      sending = false;
      if (pending.length) void pump();
    }
  }
  function inspect(node, history = false) {
    if (!(node instanceof Element)) return;
    const selector = config.messageSelector || DEFAULT_CONTENT;
    const closest = node.closest(selector);
    const candidates = closest ? [closest] : Array.from(node.querySelectorAll(selector));
    if (node.matches(selector) && !candidates.includes(node)) candidates.push(node);
    for (const item of candidates) {
      const body = extract(item), fingerprint = body.username + '\0' + body.content;
      if (seen.get(item) === fingerprint) continue;
      seen.set(item, fingerprint);
      if (history || !body.content || body.content.length > 2000) continue;
      if (pending.length >= 100) {dropped++; error = '评论过密，已丢弃以避免积压'; continue;}
      pending.push({...body, id: crypto.randomUUID(), room_url: location.href});
    }
    void pump();
  }
  async function ping() {
    try {
      const result = await chrome.runtime.sendMessage({action: 'source', body: {
        room_url: location.href, visible: document.visibilityState === 'visible',
      }});
      if (!result?.ok) error = result?.error || '桥接离线';
      else if (!pending.length) error = '';
    } catch (e) {error = e.message;}
  }
  function stop() {
    generation++;
    observer?.disconnect(); clearInterval(heartbeat);
    observer = null; heartbeat = null; pending = []; seen = new WeakMap();
  }
  function start() {
    stop();
    if (!config?.enabled || currentRoom() !== config.roomId) return;
    try {
      // Validate custom CSS selectors before observation begins.
      [config.messageSelector || DEFAULT_CONTENT, config.rowSelector || DEFAULT_ROW,
        config.usernameSelector || DEFAULT_USER].forEach(s => document.querySelector(s));
      inspect(document.documentElement, true);
      observer = new MutationObserver(records => {
        // Coalesce a render batch so we read complete rows, not transient text nodes.
        const nodes = new Set();
        for (const r of records) {
          nodes.add(r.target instanceof Element ? r.target : r.target.parentElement);
          r.addedNodes.forEach(n => {if (n instanceof Element) nodes.add(n);});
        }
        nodes.forEach(n => inspect(n));
      });
      observer.observe(document.documentElement, {childList: true, subtree: true, characterData: true});
      heartbeat = setInterval(ping, 15000);
      void ping();
    } catch (e) {error = '页面选择器无效：' + e.message; stop();}
  }
  chrome.storage.onChanged.addListener((changes, area) => {
    if (area === 'local' && changes.config) {config = changes.config.newValue; start();}
  });
  chrome.runtime.onMessage.addListener((message, sender, reply) => {
    if (message.action === 'capture_status') reply({
      enabled: !!observer, roomId: currentRoom(), sent, dropped, error,
      matchedNodes: (() => {try {return config ? document.querySelectorAll(config.messageSelector || DEFAULT_CONTENT).length : 0;} catch {return 0;}})(),
    });
  });
  chrome.storage.local.get('config').then(result => {config = result.config; start();});
})();
