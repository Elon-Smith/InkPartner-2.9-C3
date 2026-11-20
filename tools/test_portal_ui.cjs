// Browser contract tests against a deterministic device simulator; no real credentials.
// npm install --prefix build/ui-test-tools --no-save --package-lock=false playwright
// node tools/test_portal_ui.cjs
const { chromium } = require('../build/ui-test-tools/node_modules/playwright');
const fs = require('node:fs');
const path = require('node:path');
const assert = require('node:assert/strict');
const html = fs.readFileSync(path.join(__dirname, '../main/portal/index.html'), 'utf8');
const out = path.join(__dirname, '../build/portal-ui');
fs.mkdirSync(out, { recursive: true });
function device(options = {}) {
  const d = {
    config: { wifi_ssid: '', has_wifi_password: false, open_network: false, location_auto: true, location_id: '', location_name: '', screen: 'epd2in9d', showtime: 1, interval_minutes: 60, start: 0, end: 24 },
    status: { remaining_seconds: 600, phase: 'open', busy: false, wifi_ready: false, weather_ready: false, revision: 0, job: { id: 0, kind: '', state: 'idle', error: '' }, networks: [], results: [], location: { name: '', weather: '' } },
    counts: {}, password: '', commits: 0, failStatus: 0, ...options,
  };
  d.patch = p => {
    if (p.invalidate_network || (p.wifi_ssid !== undefined && p.wifi_ssid !== d.config.wifi_ssid) || p.password) {
      d.status.wifi_ready = d.status.weather_ready = false;
    }
    if (p.wifi_ssid !== undefined && p.wifi_ssid !== d.config.wifi_ssid) d.password = '';
    if (p.open_network) d.password = '';
    else if (p.password) d.password = p.password;
    for (const k of Object.keys(d.config)) if (p[k] !== undefined) d.config[k] = p[k];
    d.config.has_wifi_password = !!d.password;
    if (p.location_auto !== undefined) d.status.weather_ready = false;
    d.status.revision++;
  };
  d.start = (kind, work) => {
    d.status.busy = true;
    const id = d.status.job.id + 1;
    d.status.job = { id, kind, state: 'running', error: '' };
    setTimeout(() => {
      const error = work() || '';
      d.status.busy = false;
      d.status.job = { id, kind, state: error ? 'failed' : 'done', error };
    }, 45);
    return { job_id: id };
  };
  return d;
}
async function open(browser, d, width = 390) {
  const page = await browser.newPage({ viewport: { width, height: 844 }, deviceScaleFactor: 1 });
  const errors = [];
  page.on('pageerror', e => errors.push(e.message));
  await page.route('**/*', async route => {
    const req = route.request(), url = new URL(req.url());
    const p = url.pathname.replace('/api/v1', ''), method = req.method();
    if (!url.pathname.startsWith('/api/')) return route.fulfill({ contentType: 'text/html', body: html });
    d.counts[p] = (d.counts[p] || 0) + 1;
    if (p === '/status' && d.failStatus > 0) { d.failStatus--; return route.abort(); }
    const input = req.postData() ? JSON.parse(req.postData()) : {};
    let result = {}, code = 200;
    if (p === '/status') result = d.status;
    else if (p === '/config') { if (method === 'POST') d.patch(input); result = d.config; }
    else if (p === '/time/sync') { /* deterministic device clock */ }
    else if (p === '/wifi/scan') {
      code = 202; result = d.start('scan', () => {
        d.status.networks = d.empty ? [] : [{ ssid: '家里 Wi-Fi <test>', rssi: -40, secure: true }, { ssid: 'Guest', rssi: -70, secure: false }];
      });
    } else if (p === '/wifi/connect') {
      d.patch(input); code = 202; result = d.start('connect', () => {
        if (d.password === 'wrongpass') return '密码不正确，请检查后重试';
        d.status.wifi_ready = true;
      });
    } else if (p === '/location/search') {
      code = 202; result = d.start('search', () => {
        d.status.results = [{ id: '101010300', name: '朝阳 · 北京' }, { id: '101071201', name: '朝阳 · 辽宁' }];
      });
    } else if (p === '/location') {
      if (method === 'POST') d.patch(input);
      code = 202; result = d.start('location', () => {
        if (d.locationFailure && d.config.location_auto) return '未能自动定位，请搜索城市或区县';
        d.status.weather_ready = true;
        d.config.location_id ||= '101010100'; d.config.location_name ||= '北京';
        d.status.location = { name: d.config.location_name, weather: '晴 · 16℃' };
      });
    } else if (p === '/finish/ack') { /* commit acknowledgment */
    } else if (p === '/finish') {
      // Device rule: weather verified for another local date is invalid at finish.
      if (d.expireAtFinish) { d.expireAtFinish = false; d.status.weather_ready = false; }
      if (!d.status.wifi_ready || !d.status.weather_ready) { code = 409; result = { error: '请先验证 Wi-Fi 和天气' }; }
      else if (d.failSave) { d.failSave--; code = 500; result = { error: '保存失败，请重试；原设置未被替换' }; }
      else { d.commits++; d.status.phase = 'finished'; if (d.loseFinish) return route.abort(); }
    } else { code = 400; result = { error: '未知接口' }; }
    return route.fulfill({ status: code, contentType: 'application/json', body: JSON.stringify(result) });
  });
  await page.goto('http://setup.test/');
  return { page, errors };
}
async function idle(page) { await page.locator('#controls').evaluate(e => !e.disabled).catch(() => {}); await page.waitForFunction(() => !document.querySelector('#controls').disabled); }
async function ready(page) { await page.waitForFunction(() => !document.querySelector('#finish').disabled); }
async function noOverflow(page) { assert.equal(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth), true); }
(async () => {
  const browser = await chromium.launch({ executablePath: process.env.WEATHER_BROWSER || 'C:/Program Files (x86)/Microsoft/Edge/Application/msedge.exe', headless: true });
  let passed = 0;
  try {
    const d = device({ locationFailure: true });
    const { page, errors } = await open(browser, d);
    await idle(page); assert.equal(d.counts['/wifi/scan'], 1);
    assert.equal(await page.locator('#network').inputValue(), '');
    assert.equal(await page.locator('#finish').isDisabled(), true);
    await noOverflow(page);
    await page.screenshot({ path: path.join(out, '01-initial.png'), fullPage: true });
    passed++;
    await page.selectOption('#network', '0'); await page.fill('#password', 'wrongpass');
    await page.click('#toggle'); assert.equal(await page.locator('#password').getAttribute('type'), 'text');
    await page.click('#connect'); await page.waitForFunction(() => document.querySelector('#wifiStatus').textContent.includes('密码不正确'));
    assert.equal(d.commits, 0); assert.equal(await page.locator('#finish').isDisabled(), true); passed++;
    await page.fill('#password', 'testsecret'); await page.click('#connect');
    await page.waitForFunction(() => document.querySelector('#locationStatus').textContent.includes('未能自动定位'));
    await idle(page); assert.equal(d.status.wifi_ready, true); assert.equal(await page.locator('#finish').isDisabled(), true);
    await page.click('#searchInstead'); await page.fill('#query', '朝阳'); await page.press('#query', 'Enter');
    await page.locator('.candidate').nth(1).waitFor();
    assert.equal(await page.locator('.candidate').count(), 2);
    await page.locator('.candidate').nth(1).click(); await ready(page);
    assert.equal(d.config.location_id, '101071201'); assert.equal(d.config.location_auto, false); passed++;
    await page.locator('summary').click(); await page.selectOption('#interval', '90');
    await page.waitForFunction(() => !document.querySelector('#finish').disabled);
    const locations = d.counts['/location']; await page.reload(); await idle(page); await ready(page);
    assert.equal(await page.locator('#interval').inputValue(), '90');
    assert.equal(await page.locator('#password').inputValue(), '');
    assert.equal(d.counts['/location'], locations);
    await page.screenshot({ path: path.join(out, '02-ready.png'), fullPage: true });
    await page.click('#finish'); await page.locator('#done').waitFor({ state: 'visible' });
    assert.equal(d.commits, 1); assert.deepEqual(errors, []); passed++;
    await page.close();

    const empty = device({ empty: true }); const e = await open(browser, empty, 320);
    await idle(e.page); await noOverflow(e.page);
    assert.match(await e.page.locator('#scanNote').innerText(), /未发现网络/);
    await e.page.click('#manual'); await e.page.fill('#ssid', 'Hidden Network'); await e.page.check('#openNetwork');
    await e.page.click('#connect'); await ready(e.page);
    assert.equal(empty.config.wifi_ssid, 'Hidden Network'); assert.equal(empty.password, '');
    assert.equal(await e.page.locator('#passwordField').isHidden(), true);
    await e.page.locator('summary').click(); await noOverflow(e.page);
    await e.page.screenshot({ path: path.join(out, '03-narrow-settings.png'), fullPage: true });
    assert.deepEqual(e.errors, []); passed++;
    empty.failStatus = 2; await e.page.click('#scan');
    await e.page.locator('#connection').waitFor({ state: 'visible' });
    assert.equal(await e.page.locator('#expired').isHidden(), true);
    await idle(e.page); await ready(e.page); passed++;
    empty.failSave = 1; await e.page.click('#finish');
    await e.page.waitForFunction(() => document.querySelector('#finishStatus').textContent.includes('保存失败'));
    await ready(e.page);
    assert.equal(empty.status.phase, 'open'); assert.equal(empty.commits, 0);
    assert.equal(await e.page.locator('#done').isHidden(), true); passed++;
    empty.loseFinish = true; await e.page.click('#finish'); await e.page.locator('#done').waitFor({ state: 'visible' });
    assert.equal(empty.commits, 1); passed++;
    await e.page.close();

    const draft = device(); const r = await open(browser, draft);
    await idle(r.page);
    const savedDraft = r.page.waitForResponse(res => res.url().endsWith('/config') && (res.request().postData() || '').includes('wifi_ssid'));
    await r.page.selectOption('#network', '0'); await savedDraft;
    await r.page.waitForFunction(() => document.querySelector('#password').placeholder === '输入 Wi-Fi 密码');
    await r.page.reload(); await idle(r.page);
    assert.equal(await r.page.locator('#network').inputValue(), '0');
    assert.equal(await r.page.locator('#passwordField').isVisible(), true);
    await r.page.click('#connect');
    assert.match(await r.page.locator('#wifiStatus').innerText(), /请输入这个 Wi-Fi 的密码/);
    assert.equal(draft.counts['/wifi/connect'] || 0, 0);
    assert.deepEqual(r.errors, []); await r.page.close(); passed++;

    // Weather verified before midnight (or under another phone date) expires at
    // finish: the page must offer a weather retry, not only Wi-Fi reconnect.
    const stale = device(); const s = await open(browser, stale);
    await idle(s.page);
    await s.page.selectOption('#network', '0'); await s.page.fill('#password', 'testsecret');
    await s.page.click('#connect'); await ready(s.page);
    stale.expireAtFinish = true; await s.page.click('#finish');
    await s.page.waitForFunction(() => document.querySelector('#finishStatus').textContent.includes('请先验证'));
    await s.page.locator('#retryWeather').waitFor({ state: 'visible' });
    assert.match(await s.page.locator('#locationStatus').innerText(), /重新获取/);
    await s.page.screenshot({ path: path.join(out, '04-weather-expired-at-finish.png'), fullPage: true });
    const locates = stale.counts['/location'];
    await s.page.click('#retryWeather'); await ready(s.page);
    assert.equal(stale.counts['/location'], locates + 1); assert.equal(stale.counts['/wifi/connect'], 1);
    await s.page.click('#finish'); await s.page.locator('#done').waitFor({ state: 'visible' });
    assert.equal(stale.commits, 1); assert.deepEqual(s.errors, []); await s.page.close(); passed++;

    const expired = device(); expired.status.phase = 'expired'; expired.status.remaining_seconds = 0;
    const x = await open(browser, expired); await x.page.locator('#expired').waitFor({ state: 'visible' });
    assert.equal(expired.commits, 0); assert.deepEqual(x.errors, []); await x.page.close(); passed++;
    console.log(`PASS ${passed} browser scenarios; screenshots: ${out}`);
  } finally { await browser.close(); }
})().catch(error => { console.error(error); process.exitCode = 1; });
