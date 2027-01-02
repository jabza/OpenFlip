// Questions about cookies, in the shapes that sites ask them, and pages that only
// look like one. native/web/consent.js has to say no, and nothing else. Needs Playwright.
const { chromium } = require('playwright');
const { readFileSync } = require('node:fs');
const path = require('node:path');
const assert = require('node:assert/strict');

const script = readFileSync(path.join(__dirname, '../../native/web/consent.js'), 'utf8');
const TEXT = '<p>We and our partners use cookies to make this site better.</p>';
const button = (name, more = '') => `<button onclick="pressed(this)" ${more}>${name}</button>`;
const bar = (inside, more = 'id=cookie-banner') => `<div ${more} style="position:fixed;bottom:0;left:0;right:0;background:#eee">${inside}</div>`;
const shadow = (host, inside) => `<${host} id=host></${host}><script>{
  const root = document.getElementById('host').attachShadow({ mode: 'open' });
  root.innerHTML = ${JSON.stringify(inside)};
}</script>`;

// [what it is, the page, what gets pressed, in order]
const cases = [
  ['OneTrust', bar(TEXT + button('Accept all cookies') + button('Reject', 'id=onetrust-reject-all-handler'), 'id=onetrust-consent-sdk'), 'Reject'],
  ['GOV.UK', `<div class=cookie-banner>${TEXT}${button('Accept additional cookies')}${button('Reject additional cookies')}</div>`, 'Reject additional cookies'],
  ['a dialog without a telling name', `<div role=dialog>${TEXT}${button('Got it')}${button('Opt out')}</div>`, 'Opt out'],
  ['only needed ones', bar(TEXT + button('Allow all cookies') + button('Only allow necessary cookies')), 'Only allow necessary cookies'],
  ['German', bar('<p>Wir verwenden Cookies.</p>' + button('Alle akzeptieren') + button('Alle ablehnen')), 'Alle ablehnen'],
  ['French', bar('<p>Nous utilisons des cookies.</p>' + button('Tout accepter') + button('Continuer sans accepter')), 'Continuer sans accepter'],
  ['Spanish', bar('<p>Usamos cookies.</p>' + button('Aceptar todo') + button('Rechazar todas las cookies')), 'Rechazar todas las cookies'],
  ['Italian', bar('<p>Usiamo i cookie.</p>' + button('Accetta tutti') + button('Rifiuta tutti')), 'Rifiuta tutti'],
  ['Dutch', bar('<p>Wij gebruiken cookies.</p>' + button('Alles accepteren') + button('Alleen noodzakelijke cookies')), 'Alleen noodzakelijke cookies'],
  ['Polish', bar('<p>U\u017cywamy plik\u00f3w cookie.</p>' + button('Akceptuj\u0119 wszystkie') + button('NIE WYRA\u017bAM ZGODY')), 'NIE WYRA\u017bAM ZGODY'],
  ['Portuguese', bar('<p>Usamos cookies.</p>' + button('Aceitar todos') + button('Rejeitar tudo')), 'Rejeitar tudo'],
  ['in a shadow tree', shadow('ccm-notification', `<div role=dialog style="position:fixed;top:0">${TEXT}<button onclick="pressed(this)">Accept</button><button onclick="pressed(this)">Decline</button></div>`), 'Decline'],
  ['buttons of their own kind', shadow('pie-cookie-banner', `<div>${TEXT}<pie-button onclick="pressed(this)">Accept all</pie-button> <pie-button onclick="pressed(this)">Necessary only</pie-button></div>`), 'Necessary only'],
  ['in a frame of its own', `<iframe srcdoc='<div>${TEXT}<button onclick="parent.pressed(this)">Accept</button><button onclick="parent.pressed(this)">Reject all</button></div>'></iframe>`, 'Reject all'],
  ['the no is in its settings', bar(TEXT + button('Accept') + `<button onclick="seen.push('Manage options'); document.getElementById('cookie-banner').innerHTML = document.getElementById('next').innerHTML">Manage options</button>`) +
    `<template id=next><p>Choose</p><label><input type=checkbox checked onchange="seen.push('off')">Marketing</label><input type=checkbox checked disabled>${button('Accept all')}${button('Save choices')}</template>`, 'Manage options,off,Save choices'],
  ['and then a line to hide', `<div id=cookie-banner>${TEXT}${button('Accept')}<button onclick="seen.push('Reject'); this.parentNode.innerHTML = document.getElementById('next').innerHTML">Reject</button></div>
    <template id=next><p>You have rejected cookies.</p>${button('Hide this message')}</template>`, 'Reject,Hide this message'],
  ['a name that says nothing', `<div class="c5vrlhl atm_mk" style="position:fixed;bottom:0"><section>${TEXT}${button('Accept all')}${button('Only necessary')}</section></div>`, 'Only necessary'],
  ['only its text has the name', `<div style="position:absolute;top:0"><div id=cookieDescription>${TEXT}</div><div>${button('Accept all >')}${button('Accept only necessary >')}</div></div>`, 'Accept only necessary >'],
  ['a shadow tree deep in the page', `<main><div><div><div>${shadow('div class=trustarc_newcm_container', `<div role=dialog style="position:fixed;top:0">${TEXT}<button onclick="pressed(this)">Accept</button><button onclick="pressed(this)">Decline all</button></div>`).replace('</div class=trustarc_newcm_container>', '</div>')}</div></div></div></main>`, 'Decline all'],
  ['first its settings, then its partners', bar(TEXT + button('partners') + button('Accept') + button('Manage my choices') + button('Details')), 'Manage my choices'],
  // What it has to leave alone.
  ['a yes where the service has its no', bar(TEXT + button('Accept recommended', 'id=onetrust-reject-all-handler') + button('Read more')), ''],
  ['a button of the page that only sounds like settings', `<div role=dialog><p>Sign in. See how we use cookies.</p>${button('Manage Bookings')}${button('Choose a seat')}${button('OK')}${button('Help')}</div>`, ''],
  ['money or a yes', bar(TEXT + button('Accept and continue') + button('Settings') + button('Reject and subscribe')), ''],
  ['money without a word for no', bar(TEXT + button('Accept') + button('Options') + button('Read on for \u00a33 a month')), ''],
  ['a call', '<div role=dialog><p>Anna is calling</p>' + button('Decline') + button('Accept') + '</div>', ''],
  ['terms that need an answer', '<div role=dialog><p>Do you agree to the terms?</p>' + button('I do not agree') + button('I agree') + '</div>', ''],
  ['a page about cookies', `<main><h1>Cookies</h1>${TEXT}${button('Reject')}${button('Settings')}</main>`, ''],
  ['the settings of a shop', `<div class=privacy-menu>${button('Manage cookies')}${button('Sign out')}</div>`, ''],
];

(async () => {
  const browser = await chromium.launch({ args: ['--no-sandbox'] });
  const open = async html => {
    const page = await browser.newPage({ viewport: { width: 320, height: 390 } });
    await page.clock.install();
    await page.addInitScript(() => { window.seen = []; window.asked = []; window.webkit = { messageHandlers: { press: { postMessage: at => asked.push(at) } } }; window.pressed = e => { seen.push(e.innerText); e.closest('#cookie-banner,[role=dialog],.cookie-banner,#onetrust-consent-sdk,div')?.style.setProperty('display', 'none'); }; });
    await page.addInitScript(script);
    await page.route('https://site.test/', route => route.fulfill({ contentType: 'text/html', body: `<!DOCTYPE html><meta charset=utf-8><p>Page</p>${html}` }));
    await page.goto('https://site.test/');
    for (let i = 0; i < 10; i++) await page.clock.runFor(1000);
    return page;
  };
  for (const [name, html, wanted] of cases) {
    const page = await open(html);
    assert.equal((await page.evaluate(() => seen)).join(), wanted, name);
    await page.close();
  }
  // Real buttons, in the languages of the phone. The second list has to stay out.
  const word = source => new Function(`${script.match(/const whole = [\s\S]*?(?=\n    \/\/ The host hides)/)[0]}; return ${source}`)();
  const [REFUSE, OPEN] = [word('REFUSE'), word('OPEN')];
  for (const name of ['Reject all', 'No, thanks', "Don't enable", 'Strictly necessary', 'Reject all but necessary', 'I accept only necessary cookies', 'Nur funktionale Cookies',
    'Technisch notwendige annehmen', 'Einwilligung ablehnen', 'Rechazarlas todas', 'No, gracias', 'Refuser et continuer', 'Interdire tous les cookies', 'Rifiuta e continua',
    'Niet akkoord', 'Liever niet', 'Nee', 'Odmowa', 'Zaakceptuj tylko niezb\u0119dne', 'N\u00e3o aceito']) assert.equal(REFUSE.test(name), true, name);
  for (const name of ['Accept all', 'Accept recommended', 'Accept and continue', 'Alle akzeptieren', 'Aceptar y continuar', 'Tout accepter', 'Accetta', 'Akkoord', 'Akceptuj\u0119',
    'Nothing found', 'Note', 'Nieuws', 'Necessary cookies', 'Required', 'Turn off the lights']) assert.equal(REFUSE.test(name), false, name);
  for (const name of ['Cookie settings', 'Your privacy choices', 'Advanced settings', 'Datenschutzeinstellungen', 'Nein, anpassen', 'M\u00e1s opciones', 'Plus d\'options',
    'Nee, pas aan', 'Wi\u0119cej opcji']) assert.equal(OPEN.test(name), true, name);
  for (const name of ['Manage Bookings', 'Change language', 'Choose a store', 'View basket', 'Privacy policy', 'Alle ausw\u00e4hlen', 'Our partners']) assert.equal(OPEN.test(name), false, name);

  // A site that takes nothing but a real press. The host has one, once the script says where.
  const strict = await open(bar(TEXT + button('Accept all') + '<button id=no onclick="event.isTrusted && pressed(this)">Reject all</button>', 'id=didomi-host'));
  assert.deepEqual(await strict.evaluate(() => [seen, asked.length > 0]), [[], true]);
  await strict.mouse.click(...await strict.evaluate(() => asked[0]));
  assert.deepEqual(await strict.evaluate(() => seen), ['Reject all']);

  // YouTube: the button is at the end of a long text in a box of its own, and shows long before the page listens to it.
  // One press isn't enough then, and a yes is never an answer.
  const long = (listens, trusted) => `<div class=consent-bump-v2-lightbox style="position:fixed;inset:0"><div id=text style="height:160px;overflow:auto">${TEXT}<p style="height:900px">More</p>
    ${button('Accept all')}<button id=no>Reject all</button><button onclick="pressed(this)">More options</button></div><button style="position:fixed;bottom:0">Read more</button></div>
    <script>setTimeout(() => no.addEventListener('click', event => { if (${!trusted} || event.isTrusted) { seen.push('Reject all'); document.querySelector('.consent-bump-v2-lightbox').remove(); } }), ${listens})</script>`;
  const late = await open(long(25000, false));
  assert.deepEqual(await late.evaluate(() => seen), []);
  for (let i = 0; i < 30; i++) await late.clock.runFor(1000);
  assert.deepEqual(await late.evaluate(() => seen), ['Reject all']);
  const far = await open(long(0, true));
  assert.equal(await far.evaluate(([x, y]) => document.elementFromPoint(x, y).id, await far.evaluate(() => asked[0])), 'no');
  // A banner in the page itself doesn't scroll away what somebody reads.
  const top = await open(`<div class=cookie-banner>${TEXT}${button('Accept')}<button>Reject</button></div><p style="height:3000px">Long</p><script>scrollTo(0, 1500)</script>`);
  assert.deepEqual(await top.evaluate(() => [scrollY, asked.length]), [1500, 0]);

  // A line that only wants an OK goes, without one.
  const notice = await open(bar('<p>This site uses cookies.</p>' + button('OK')));
  assert.deepEqual(await notice.evaluate(() => [seen.length, document.getElementById('cookie-banner').checkVisibility()]), [0, false]);
  // The host hides the known boxes until this mark. They have to come back when
  // only the owner can answer, and when the owner opens them later.
  for (const html of [cases[0][1], bar(TEXT + button('Accept') + button('Subscribe'), 'id=didomi-host'), '<div id=didomi-host>Cookies</div>'])
    assert.equal(await (await open(html)).evaluate(() => document.documentElement.hasAttribute('data-keypad-asked')), true);
  await browser.close();
  console.log('OPENFLIP_WEB_CONSENT_OK');
})().catch(error => { console.error(error); process.exit(1); });
