(function () {
  const ID = 'lume-read-aloud';

  const existing = document.getElementById(ID);
  if (existing) {
    speechSynthesis.cancel();
    document.body.style.paddingTop = existing.dataset.prevPadding || '';
    existing.remove();
    return;
  }

  function extractText() {
    if (window.location.hostname.includes('oreilly.com')) {
      const main = document.querySelector('main');
      if (main && main.innerText.trim().length > 200) {
        return main.innerText.replace(/\n{3,}/g, '\n\n').trim();
      }
    }

    const selectors = [
      'article', '[role="main"]', 'main', '#mw-content-text',
      '.article-body', '.post-content', '.entry-content', '.story-body',
      '#content', '.content',
    ];
    for (const sel of selectors) {
      const el = document.querySelector(sel);
      if (el && el.innerText.trim().length > 200) {
        const clone = el.cloneNode(true);
        clone.querySelectorAll(
          'script,style,nav,footer,.sidebar,figure,sup,.mw-editsection,table'
        ).forEach(e => e.remove());
        return clone.innerText.replace(/\n{3,}/g, '\n\n').trim();
      }
    }
    return document.body.innerText.trim();
  }

  const rawText = extractText();
  if (window.location.hostname.includes('oreilly.com') && rawText.length < 200) {
    alert("Lume: Waiting for O'Reilly content to load. Please wait for the chapter to appear, then click the bookmark again.");
    return;
  }

  const chunks = (rawText.match(/[^.!?\n]{1,260}(?:[.!?\n]+|$)/g) || [rawText]).map(s => s.trim()).filter(Boolean);
  let idx = 0;
  let playing = false;
  let paused = false;
  let speakGen = 0;
  let voices = [];
  const prevPadding = document.body.style.paddingTop || '';

  function loadVoices() {
    const all = speechSynthesis.getVoices();
    voices = all.filter(v => v.lang.startsWith('en'));
    if (!voices.length) voices = all;
    return voices;
  }

  const bar = document.createElement('div');
  bar.id = ID;
  bar.dataset.prevPadding = prevPadding;
  Object.assign(bar.style, {
    position: 'fixed', top: '0', left: '0', right: '0', zIndex: '2147483647',
    background: '#0d0f1d', color: '#e6e8f5', fontFamily: 'system-ui,sans-serif',
    fontSize: '13px', display: 'flex', alignItems: 'center', gap: '10px',
    padding: '6px 14px', boxShadow: '0 2px 10px rgba(0,0,0,0.5)',
    borderBottom: '2px solid #f35670',
  });

  function mkBtn(text, fn) {
    const b = document.createElement('button');
    b.textContent = text;
    Object.assign(b.style, {
      background: '#1a1d35', color: '#e6e8f5', border: '1px solid #2f355c',
      borderRadius: '6px', padding: '4px 11px', fontSize: '13px', cursor: 'pointer',
    });
    b.onmouseover = () => { b.style.background = '#282d52'; };
    b.onmouseout  = () => { b.style.background = '#1a1d35'; };
    b.onclick = fn;
    return b;
  }

  function mkSelect(styles) {
    const s = document.createElement('select');
    Object.assign(s.style, {
      background: '#1a1d35', color: '#e6e8f5', border: '1px solid #2f355c',
      borderRadius: '6px', padding: '4px 8px', fontSize: '13px',
      ...styles,
    });
    return s;
  }

  const tag = document.createElement('span');
  tag.textContent = 'LUME';
  Object.assign(tag.style, { color: '#f35670', fontWeight: '800', letterSpacing: '1.6px', fontSize: '11px' });

  const playBtn = mkBtn('▶', togglePlay);
  const stopBtn = mkBtn('■', stop);
  const backBtn = mkBtn('«', () => {
    idx = Math.max(0, idx - 1);
    updateProg();
    if (playing || paused) { paused = false; playing = true; playBtn.textContent = '⏸'; speak(); }
  });
  const fwdBtn = mkBtn('»', () => {
    if (idx < chunks.length - 1) {
      idx += 1;
      updateProg();
      if (playing || paused) { paused = false; playing = true; playBtn.textContent = '⏸'; speak(); }
    } else {
      stop();
    }
  });

  const voiceSel = mkSelect({ maxWidth: '220px' });
  const speedSel = mkSelect({ width: '72px' });
  [['0.75x','0.75'],['1x','1'],['1.25x','1.25'],['1.5x','1.5'],['1.75x','1.75'],['2x','2']].forEach(([l, v]) => {
    const o = new Option(l, v);
    if (v === '1') o.selected = true;
    speedSel.add(o);
  });

  const prog = document.createElement('span');
  Object.assign(prog.style, { fontSize: '11px', color: '#9299bd', minWidth: '60px' });

  const closeBtn = mkBtn('✕', close);
  closeBtn.style.marginLeft = 'auto';
  closeBtn.style.color = '#ff7a90';

  bar.append(tag, backBtn, playBtn, fwdBtn, stopBtn, voiceSel, speedSel, prog, closeBtn);
  document.body.prepend(bar);
  document.body.style.paddingTop = '42px';

  function populateVoices() {
    const mv = loadVoices();
    voiceSel.innerHTML = '';
    mv.forEach((v, i) => {
      const label = v.name
        .replace(/^\S+ (?=\S+ )/, '')
        .replace(/ Online$/, '')
        .replace(/ \(Natural\)$/, '')
        .replace(/ - /, ' · ');
      voiceSel.add(new Option(label, i));
    });
  }
  populateVoices();
  speechSynthesis.onvoiceschanged = populateVoices;

  function speak() {
    const myGen = ++speakGen;
    speechSynthesis.cancel();
    if (idx >= chunks.length) { stop(); return; }
    const utt = new SpeechSynthesisUtterance(chunks[idx]);
    utt.voice = voices[parseInt(voiceSel.value, 10)] || voices[0] || null;
    utt.rate = parseFloat(speedSel.value);
    utt.onend = () => {
      if (myGen !== speakGen || !playing) return;
      idx++;
      updateProg();
      speak();
    };
    utt.onerror = (ev) => {
      if (myGen !== speakGen || !playing) return;
      if (ev && (ev.error === 'canceled' || ev.error === 'interrupted')) return;
      idx++;
      updateProg();
      speak();
    };
    speechSynthesis.speak(utt);
    updateProg();
  }

  function updateProg() {
    prog.textContent = chunks.length ? `${Math.min(idx + 1, chunks.length)} / ${chunks.length}` : '0 / 0';
  }

  function togglePlay() {
    if (playing) {
      playing = false;
      paused = true;
      playBtn.textContent = '▶';
      speechSynthesis.pause();
    } else if (paused) {
      playing = true;
      paused = false;
      playBtn.textContent = '⏸';
      speechSynthesis.resume();
    } else {
      playing = true;
      playBtn.textContent = '⏸';
      speak();
    }
  }

  function stop() {
    speakGen++;
    playing = false;
    paused = false;
    idx = 0;
    speechSynthesis.cancel();
    playBtn.textContent = '▶';
    updateProg();
  }

  function close() {
    stop();
    document.body.style.paddingTop = bar.dataset.prevPadding || '';
    bar.remove();
  }

  updateProg();
})();
