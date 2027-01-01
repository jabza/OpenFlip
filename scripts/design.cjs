// Loopback-only development server. No directory listing, device access or writes.
'use strict';
const http = require('node:http');
const fs = require('node:fs');
const path = require('node:path');
const {URL} = require('node:url');
const root = path.resolve(__dirname, '..');
const files = new Map();
const types = {css:'text/css', html:'text/html', js:'text/javascript', png:'image/png', ttf:'font/ttf'};
const captures = ['home','rain','tools','camera','browser','whatsapp','whatsapp-tools','wikipedia','uber','uber-tools','minimal','minimal-tools',
                  'one-bit','call','cover-home','cover-call','splash','cover-splash','restored'];
for (const name of ['index.html','style.css','ui.js','model.js','browser.js','rain.js','web-tools.js',
                    'design/index.html','design/review.css','design/review.js',
                    'brand.js','fonts/ink.js','fonts/rain.js','fonts/VT323-Regular.ttf'])
  files.set('/'+name, path.join(root, 'simulator', name));
for (const name of captures)
  files.set('/arm/'+name+'.png', path.join(root,'out','frames',name+'.png'));
files.set('/design.js', path.join(__dirname, 'design-client.js'));
function stat(file) {
  try {
    const info = fs.statSync(file);
    return info.isFile() && fs.realpathSync(file) === file ? info : null;
  } catch { return null; }
}
function versions() {
  const sets = {css:[], ui:[], arm:[]};
  for (const [name,file] of files) {
    const group = name.endsWith('.css') ? 'css' : name.endsWith('.png') ? 'arm' : 'ui';
    sets[group].push(stat(file)?.mtimeMs || 0);
  }
  return Object.fromEntries(Object.entries(sets).map(([k,v])=>[k,Math.max(...v)]));
}
function serve(req,res) {
  const send = (code, type, body) => {
    res.writeHead(code, {'Content-Type':type, 'Cache-Control':'no-store',
      'X-Content-Type-Options':'nosniff','Cross-Origin-Resource-Policy':'same-origin'});
    res.end(req.method === 'HEAD' ? undefined : body);
  };
  if (!['GET','HEAD'].includes(req.method)) return send(405,'text/plain','Read only');
  if (!['localhost:2720','127.0.0.1:2720'].includes(req.headers.host)) return send(403,'text/plain','Local only');
  try {
    const url = new URL(req.url,'http://127.0.0.1:2720');
    const name = url.pathname === '/' ? '/index.html' :
                 url.pathname === '/design/' ? '/design/index.html' : url.pathname;
    if (name === '/versions') return send(200,'application/json',JSON.stringify(versions()));
    const file = files.get(name);
    if (file && stat(file)) {
      let data = fs.readFileSync(file);
      if (name === '/index.html' && url.searchParams.has('live'))
        data = data.toString().replace('</head>','<script defer src="design.js"></script></head>');
      return send(200,types[path.extname(file).slice(1)],data);
    }
  } catch { /* A file can change during a hot reload. */ }
  send(404,'text/plain','No preview');
}
if (require.main === module)
  http.createServer(serve).listen(2720,'127.0.0.1',()=>console.log('OpenFlip http://127.0.0.1:2720/?live'));
module.exports = {serve, versions};
