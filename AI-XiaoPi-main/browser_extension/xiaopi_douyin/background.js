/* Network requests remain in the extension, not in the Douyin page context. */
chrome.runtime.onMessage.addListener((message, sender, reply) => {
  if (sender.id !== chrome.runtime.id || !['ingest', 'source', 'health'].includes(message?.action)) return;
  (async () => {
    const {config} = await chrome.storage.local.get('config');
    if (message.action !== 'health') {
      const match = /^https:\/\/live\.douyin\.com\/(\d+)\/?(?:[?#].*)?$/.exec(sender.tab?.url || '');
      if (!config?.enabled || !match || match[1] !== config.roomId) throw new Error('该直播间未启用采集');
      // Do not trust a room URL supplied by a DOM-derived message.
      message.body.room_url = `https://live.douyin.com/${match[1]}`;
    }
    const response = await fetch(`http://127.0.0.1:8888/${message.action}`, {
      method: message.action === 'health' ? 'GET' : 'POST',
      headers: {'Content-Type': 'application/json', 'X-Xiaopi-Token': config?.token || ''},
      ...(message.action === 'health' ? {} : {body: JSON.stringify(message.body)}),
      signal: AbortSignal.timeout(5000),
    });
    if (!response.ok) throw new Error(await response.text());
    return {ok: true, data: await response.json()};
  })().then(reply, error => reply({ok: false, error: error.message}));
  return true;
});
