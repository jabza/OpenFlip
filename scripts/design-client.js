// Injected only by the local design server when ?live is present.
(() => {
  const style = document.createElement('style');
  style.textContent = `
    #arm-toggle{display:flex;align-items:center;gap:9px;color:#d9e1df;margin-left:auto}
    #arm-toggle::before{content:'';width:7px;height:7px;border-radius:50%;background:var(--a)}
    #arm-toggle[aria-pressed=true]{color:var(--a)}
    #arm-toggle+.reset{margin-left:0}
    .arm-preview{width:240px;max-width:100%;justify-self:center}
    .arm-preview select{background:#181f20;color:#e2edeb;width:100%;border:1px solid #394344;
        padding:9px;font:inherit;border-radius:6px;margin:0 0 12px}
    .arm-preview img{display:block;image-rendering:pixelated;background:black;width:240px}
    .arm-preview p{color:#a1acaf;line-height:1.5;font-size:13px}
    @media(max-width:960px){.arm-preview{grid-column:1/-1}}
    @media(max-width:620px){.arm-preview{order:2}}
  `;
  document.head.append(style);
  const button = document.createElement('button');
  button.id = 'arm-toggle';
  button.textContent = 'ARM preview';
  document.querySelector('#reset').before(button);
  const preview = document.createElement('aside');
  preview.className = 'arm-preview';
  preview.innerHTML = '<h2>Native LVGL</h2><select aria-label="ARM capture"></select><img width="240" alt="ARM renderer capture"><p>Static frame from the ARM build. Use the phone for interactive controls.</p>';
  document.querySelector('main').append(preview);
  const select = preview.querySelector('select');
  const screens = {home:'Home',rain:'Matrix rain',tools:'Tools',camera:'Camera',browser:'Browser',
    whatsapp:'WhatsApp','whatsapp-tools':'WhatsApp in Tools',wikipedia:'Wikipedia',uber:'Uber','uber-tools':'Uber in Tools',
    minimal:'Minimal', 'minimal-tools':'Minimal tools','one-bit':'One Bit',
    call:'Incoming call','cover-home':'Cover','cover-call':'Cover call',splash:'Splash','cover-splash':'Cover splash'};
  for (const [id,label] of Object.entries(screens)) select.add(new Option(label,id));
  let last;
  function capture() {
    preview.querySelector('img').src = '/arm/'+select.value+'.png?v='+(last?.arm || 0);
  }
  function toggle(show) {
    button.setAttribute('aria-pressed',String(show));
    preview.hidden = !show;
    document.querySelector('.notes').hidden = show;
    if (show) capture();
  }
  select.onchange = () => { capture(); select.blur(); };
  select.onkeydown = event => event.stopPropagation();
  button.onclick = () => { toggle(preview.hidden); button.blur(); };
  toggle(false);
  async function update() {
    try {
      if (document.hidden) return;
      const value = await (await fetch('/versions')).json();
      if (last && last.ui !== value.ui) { location.reload(); return; }
      if (last && value.css !== last.css)
        document.querySelector('link[rel=stylesheet]').href = '/style.css?v='+value.css;
      const changed = !last || last.arm !== value.arm;
      last = value;
      if (changed && !preview.hidden) capture();
    } catch { /* Keep the current simulation usable while the server restarts. */ }
    finally { setTimeout(update,1500); }
  }
  update();
})();
