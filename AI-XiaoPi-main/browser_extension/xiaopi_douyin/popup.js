const fields = ['token', 'messageSelector', 'rowSelector', 'usernameSelector'];
let tab, config;
async function refresh() {
  const status = document.querySelector('#status');
  try {
    const result = await chrome.runtime.sendMessage({action: 'health'});
    let capture;
    if (tab?.id) {try {capture = await chrome.tabs.sendMessage(tab.id, {action: 'capture_status'});} catch {}}
    status.textContent = [
      result?.ok ? '本地桥接在线' : '桥接离线：请运行 run_live.sh',
      capture?.enabled ? '当前页面采集已启用' : '当前页面未启用采集',
      `页面匹配评论元素：${capture?.matchedNodes ?? '未知'}`,
      `当前页已发送：${capture?.sent ?? 0}，丢弃：${capture?.dropped ?? 0}`,
      `桥接接收评论：${result?.data?.accepted_comments ?? 0}`,
      `带货助手/诊断客户端：${result?.data?.bot_clients ?? 0}`,
      capture?.error || (!result?.ok ? result?.error : '') || '',
      '启用后有新评论但仍为 0：需要检查此直播间的页面选择器。',
    ].join('\n');
  } catch (e) {status.textContent = e.message;}
}
(async () => {
  [tab] = await chrome.tabs.query({active: true, currentWindow: true});
  config = (await chrome.storage.local.get('config')).config || {};
  fields.forEach(field => {document.getElementById(field).value = config[field] || '';});
  const match = /^https:\/\/live\.douyin\.com\/(\d+)\/?(?:[?#].*)?$/.exec(tab?.url || '');
  document.querySelector('#room').textContent = match ? '当前直播间：' + match[1] : '请打开 https://live.douyin.com/数字，再点扩展图标';
  document.querySelector('#enable').disabled = !match;
  document.querySelector('#enable').addEventListener('click', async () => {
    const next = {enabled: true, roomId: match[1]};
    fields.forEach(field => {next[field] = document.getElementById(field).value.trim();});
    if (next.token.length < 32) {document.querySelector('#status').textContent = '请先复制桥接页面的完整配对令牌'; return;}
    await chrome.storage.local.set({config: next}); await refresh();
  });
  document.querySelector('#disable').addEventListener('click', async () => {
    const current = (await chrome.storage.local.get('config')).config || {};
    await chrome.storage.local.set({config: {...current, enabled: false}}); await refresh();
  });
  await refresh();
  setInterval(refresh, 2000);
})().catch(error => {document.querySelector('#status').textContent = error.message;});
