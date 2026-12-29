// Drives the page in a browser against a running simulated pair. usage: node page.js http://address out-folder
const {chromium} = require('playwright')
;(async () => {
  const [,, url, out] = process.argv, errors = []
  const b = await chromium.launch({args: ['--no-sandbox', '--no-proxy-server']})
  const shot = async (name, o) => { const c = await b.newContext(o), p = await c.newPage(); p.on('pageerror', e => errors.push(e.message)); p.on('console', m => m.type() === 'error' && errors.push(m.text())); await p.goto(url); await p.waitForSelector('#s-sound:not([hidden])'); await p.waitForTimeout(400)
    const w = await p.evaluate(() => document.documentElement.scrollWidth - innerWidth); if (w > 0) errors.push(name + ' scrolls sideways by ' + w)
    await p.screenshot({path: `${out}/${name}.png`, fullPage: true}); return p }
  const phone = {viewport: {width: 360, height: 740}, deviceScaleFactor: 2, hasTouch: true, isMobile: true}
  await shot('desktop', {viewport: {width: 1100, height: 800}})
  await shot('phone-dark', {...phone, colorScheme: 'dark'})
  const p = await shot('phone', phone), st = () => p.evaluate(() => fetch('/api/v1/state').then(r => r.json()))
  const is = (what, ok, v) => console.log(ok ? 'ok  ' : 'FAIL', what, ok ? '' : JSON.stringify(v))
  await p.click('text=More bass'); await p.waitForTimeout(600); let s = await st(); is('preset', s.sound.gains_db[0] === 5, s.sound)
  await p.locator('#eq input').nth(8).fill('-7'); await p.locator('#balance').fill('-30'); await p.check('#swap'); await p.waitForTimeout(700); s = await st(); is('band, balance, swap', s.sound.gains_db[8] === -7 && s.sound.balance === -30 && s.sound.swap, s.sound)
  await p.waitForTimeout(3500); is('page keeps showing it', await p.locator('#balance').inputValue() === '-30' && await p.locator('#eq input').nth(8).inputValue() === '-7')
  is('airplay delay starts at 0.5 s', s.sound.airplay_delay_ms === 500 && await p.locator('#ap-delay').inputValue() === '500', s.sound); await p.selectOption('#ap-delay', '1000'); await p.waitForTimeout(700); s = await st(); is('airplay delay', s.sound.airplay_delay_ms === 1000 && s.sound.balance === -30, s.sound)
  // balance under a finger: sticks to the centre, keys still reach 5 %
  const bal = p.locator('#balance'), box = await bal.boundingBox(), x = v => box.x + 8 + (box.width - 16) * (v + 100) / 200, y = box.y + box.height / 2
  await p.mouse.move(x(-30), y); await p.mouse.down(); await p.mouse.move(x(-12), y, {steps: 4}); const near = await bal.inputValue()
  await p.mouse.move(x(6), y, {steps: 4}); const mid = await bal.inputValue(); await p.mouse.move(x(11), y, {steps: 3}); const past = await bal.inputValue(); await p.mouse.move(x(-6), y, {steps: 3}); await p.mouse.up()
  is('balance snaps to the centre and lets go', near === '-10' && mid === '0' && past === '10' && await bal.inputValue() === '0' && await p.textContent('#bal-t') === 'Centre', [near, mid, past, await bal.inputValue()])
  await p.waitForTimeout(500); is('snapped value is sent', (await st()).sound.balance === 0)
  await bal.press('ArrowRight'); is('keys reach 5 %', await bal.inputValue() === '5'); await bal.press('ArrowLeft')
  // own presets
  const mine = () => p.locator('#mine button').allTextContents(), err = () => p.textContent('#keep-e')
  const keep = async n => { await p.click('#keep-open'); await p.fill('#keep-name', n); await p.press('#keep-name', 'Enter'); await p.waitForTimeout(400) }
  await p.locator('#eq input').nth(0).fill('3'); await keep('flat'); is('built-in name refused', (await err()).includes('built-in')); await p.click('#keep-no')
  await keep('Kuchnia <b>ż'); is('preset saved and shown', (await mine()).join() === 'Kuchnia <b>ż', await mine()); is('and marked as the one in use', await p.locator('#mine button').getAttribute('aria-pressed') === 'true')
  await p.screenshot({path: `${out}/preset.png`, fullPage: true})
  await p.click('text=Flat'); await p.waitForTimeout(300); await p.locator('#mine button').click(); await p.waitForTimeout(500); s = await st(); is('preset applied', s.sound.gains_db[0] === 3 && s.sound.gains_db[8] === -7, s.sound)
  await p.locator('#eq input').nth(0).fill('4'); await p.click('#keep-open'); is('offers the name last used', await p.inputValue('#keep-name') === 'Kuchnia <b>ż'); await p.press('#keep-name', 'Enter'); await p.waitForTimeout(400)
  is('asks before replacing', (await err()).includes('already') && await p.textContent('#keep-save') === 'Replace it', await err()); await p.locator('#keep').screenshot({path: `${out}/replace.png`})
  await p.click('#keep-save'); await p.waitForTimeout(400); s = await st(); is('replaced', s.sound.presets.length === 1 && s.sound.presets[0].gains_db[0] === 4, s.sound.presets)
  await keep('Film'); const q = await b.newPage(); await q.goto(url); await q.waitForSelector('#mine button'); is('another device sees them', (await q.locator('#mine button').allTextContents()).join() === 'Kuchnia <b>ż,Film'); await q.close()
  await p.click('#del-open'); await p.waitForTimeout(200); await p.screenshot({path: `${out}/delete.png`, fullPage: true}); await p.click('text=Delete Film'); await p.waitForTimeout(500); await p.click('#del-open'); is('one deleted, one left', (await mine()).join() === 'Kuchnia <b>ż', await mine())
  await p.fill('#new-name', 'Kuchnia "2"'); await p.click('#rename button'); await p.waitForTimeout(500); is('bad name explained', (await p.textContent('#rename-e')).includes('quotes'), await p.textContent('#rename-e'))
  await p.fill('#new-name', 'Kuchnia <b>'); await p.click('#rename button'); await p.waitForTimeout(600); is('name', await p.textContent('h1') === 'Kuchnia <b>', await p.textContent('h1'))
  await p.click('#scan'); await p.waitForSelector('#nets button', {timeout: 15000}); await p.screenshot({path: `${out}/scan.png`, fullPage: true})
  await p.locator('#nets button').first().click(); await p.fill('#pw', 'abc'); await p.click('#join .main'); await p.waitForTimeout(400); is('short password explained', (await p.textContent('#join-e')).includes('8 to 63'), await p.textContent('#join-e'))
  await p.fill('#pw', 'zle-haslo-1'); await p.screenshot({path: `${out}/join.png`}); await p.click('#join .main'); await p.waitForTimeout(500); await p.screenshot({path: `${out}/moving.png`})
  const port = new URL(url).port ? ':' + new URL(url).port : '', links = () => p.locator('#notes a').evaluateAll(l => l.map(a => [a.getAttribute('href'), a.textContent, a.target, a.rel].join(' ')))
  const want = ['http://sharpstereo.local', 'http://192.168.77.1'].map(a => [a + port, a + port, '_blank', 'noopener'].join(' '))
  is('both addresses are links', (await links()).join() === want.join(), await links())
  is('named pair, foreign and lookalike addresses', await p.evaluate(() => linked('a http://sharpstereo-4f2k.local. b http://evil.example, http://192.168.77.100 http://sharpstereo.local.evil.example http://sharpstereo.local@evil.example c').filter(x => x.href).map(x => x.textContent).join()) === 'http://sharpstereo-4f2k.local')
  await p.waitForFunction(() => document.querySelector('#notes').textContent.includes('was refused'), null, {timeout: 40000}); await p.screenshot({path: `${out}/refused.png`}); is('refused password explained after the speakers return', true)
  await p.click('details summary >> text=Button and light'); await p.locator('details').last().screenshot({path: `${out}/help.png`})
  console.log(errors.filter(e => !/ERR_|status of 4/.test(e)).length ? 'FAIL errors ' + errors.join('; ') : 'ok   no script errors'); await b.close()
})().catch(e => { console.log('FAIL', e.message); process.exit(1) })
