(async () => {
  const ID    = 'lume-ext-bar';
  const STORE = 'lume_prefs';

  // Toggle off cleanly if already present
  const existingBar = document.getElementById(ID);
  if (existingBar) {
    speechSynthesis.cancel();
    const oldHl = document.getElementById('lume-hl-current');
    if (oldHl && oldHl.parentNode) {
      while (oldHl.firstChild) oldHl.parentNode.insertBefore(oldHl.firstChild, oldHl);
      oldHl.parentNode.removeChild(oldHl);
    }
    document.documentElement.style.marginTop = existingBar.dataset.prevMargin || '';
    existingBar.remove();
    return;
  }

  function extractText() {
    if (window.location.hostname.includes('oreilly.com')) {
      const main = document.querySelector('main');
      if (main) {
        const text = main.innerText.trim();
        if (text.length > 200) return text.replace(/\n{3,}/g, '\n\n');
        if (text.length === 0) return '';
      }
    }

    const selectors = [
      'article', '[role="main"]', 'main',
      '#mw-content-text',
      '.article-body', '.post-content', '.entry-content',
      '.story-body', '.article__body', '.post__content',
      '#content', '.content',
    ];
    for (const sel of selectors) {
      const el = document.querySelector(sel);
      if (el && el.innerText.trim().length > 200) {
        const clone = el.cloneNode(true);
        clone.querySelectorAll(
          'script,style,nav,footer,aside,.sidebar,figure,sup,' +
          '.mw-editsection,.advertisement,.related-articles,table'
        ).forEach(e => e.remove());
        return clone.innerText.replace(/\n{3,}/g, '\n\n').trim();
      }
    }
    return document.body.innerText.trim().substring(0, 50000);
  }

  async function waitForContent(maxRetries = 5) {
    for (let i = 0; i < maxRetries; i++) {
      const text = extractText();
      if (text && text.length > 200) return text;
      await new Promise(resolve => setTimeout(resolve, 400 * (i + 1)));
    }
    return extractText() || document.body.innerText.trim().substring(0, 50000);
  }

  function toChunks(text) {
    const paras = text.split(/\n\n+/).filter(p => p.trim().length > 0);
    const out = [];
    for (const p of paras) {
      const sentences = p.match(/[^.!?]{1,260}[.!?]+|[^.!?]{1,260}$/g) || [p];
      out.push(...sentences.map(s => s.trim()).filter(Boolean));
    }
    return out;
  }

  const text = await waitForContent();
  const chunks = toChunks(text);
  let idx = 0;
  let playing = false;
  let paused = false;
  let speakGen = 0;
  let allVoices = [];
  let _utt = null;
  let prefs = { voiceIdx: 0, rate: '1' };

  chrome.storage.local.get(STORE, data => {
    if (data[STORE]) prefs = { ...prefs, ...data[STORE] };
    applyPrefs();
  });

  function savePrefs() {
    chrome.storage.local.set({ [STORE]: prefs });
  }

  function applyPrefs() {
    if (voiceSel && allVoices.length > prefs.voiceIdx) {
      voiceSel.value = prefs.voiceIdx;
    }
    if (rateSel) rateSel.value = prefs.rate;
  }

  const bar = document.createElement('div');
  bar.id = ID;
  bar.dataset.prevMargin = document.documentElement.style.marginTop || '';

  if (chunks.length === 0) {
    bar.className = 'lume-loading';
    const loadMsg = document.createElement('span');
    loadMsg.className = 'lume-label';
    loadMsg.textContent = 'LUME - Loading content...';
    bar.append(loadMsg);
    document.body.prepend(bar);
    document.documentElement.style.marginTop = '44px';
    return;
  }

  const makeBtn = (label, title, fn) => {
    const b = document.createElement('button');
    b.className = 'lume-btn';
    b.textContent = label;
    b.title = title;
    b.addEventListener('click', fn);
    return b;
  };

  const label = document.createElement('span');
  label.className = 'lume-label';
  label.textContent = 'LUME';

  const backBtn = makeBtn('«', 'Previous sentence', () => {
    idx = Math.max(0, idx - 1);
    updateProg();
    if (playing || paused) {
      paused = false;
      playing = true;
      playBtn.textContent = '⏸';
      speakChunk();
    }
  });
  const playBtn = makeBtn('▶', 'Play / Pause', togglePlay);
  const fwdBtn = makeBtn('»', 'Next sentence', () => {
    if (idx < chunks.length - 1) {
      idx += 1;
      updateProg();
      if (playing || paused) {
        paused = false;
        playing = true;
        playBtn.textContent = '⏸';
        speakChunk();
      }
    } else {
      lumeStop();
    }
  });
  const stopBtn = makeBtn('■', 'Stop', lumeStop);

  const voiceSel = document.createElement('select');
  voiceSel.className = 'lume-select lume-voice-sel';
  voiceSel.title = 'Voice';
  voiceSel.addEventListener('change', () => {
    prefs.voiceIdx = parseInt(voiceSel.value, 10);
    savePrefs();
    if (playing || paused) {
      paused = false;
      playing = true;
      playBtn.textContent = '⏸';
      speakChunk();
    }
  });

  const rateSel = document.createElement('select');
  rateSel.className = 'lume-select';
  rateSel.title = 'Speed';
  [['0.75x','0.75'],['1x','1'],['1.25x','1.25'],['1.5x','1.5'],['1.75x','1.75'],['2x','2']].forEach(([l, v]) => {
    const o = new Option(l, v);
    if (v === '1') o.selected = true;
    rateSel.add(o);
  });
  rateSel.addEventListener('change', () => {
    prefs.rate = rateSel.value;
    savePrefs();
    if (playing || paused) {
      paused = false;
      playing = true;
      playBtn.textContent = '⏸';
      speakChunk();
    }
  });

  const prog = document.createElement('span');
  prog.className = 'lume-prog';

  const closeBtn = makeBtn('✕', 'Close', () => {
    lumeStop();
    document.documentElement.style.marginTop = bar.dataset.prevMargin || '';
    bar.remove();
  });
  closeBtn.className += ' lume-close';

  bar.append(label, backBtn, playBtn, fwdBtn, stopBtn, voiceSel, rateSel, prog, closeBtn);
  document.body.prepend(bar);
  document.documentElement.style.marginTop = '44px';

  function populateVoices() {
    allVoices = speechSynthesis.getVoices().filter(v => v.lang.startsWith('en'));
    if (!allVoices.length) allVoices = speechSynthesis.getVoices();

    voiceSel.innerHTML = '';
    allVoices.forEach((v, i) => {
      const display = v.name
        .replace(/^\S+ (?=\S+ )/, '')
        .replace(/ Online$/, '')
        .replace(/ \(Natural\)$/, '')
        .replace(/ - .+/, '');
      voiceSel.add(new Option(display, i));
    });
    applyPrefs();
    updateProg();
  }

  if (speechSynthesis.getVoices().length > 0) populateVoices();
  speechSynthesis.addEventListener('voiceschanged', populateVoices);

  function speakChunk() {
    const myGen = ++speakGen;
    speechSynthesis.cancel();
    if (idx >= chunks.length) {
      lumeStop();
      return;
    }
    _utt = new SpeechSynthesisUtterance(chunks[idx]);
    const vi = parseInt(voiceSel.value, 10);
    _utt.voice = allVoices[isNaN(vi) ? 0 : vi] || allVoices[0] || null;
    _utt.rate = parseFloat(rateSel.value);
    _utt.onend = () => {
      if (myGen !== speakGen || !playing) return;
      idx++;
      updateProg();
      speakChunk();
    };
    _utt.onerror = (ev) => {
      if (myGen !== speakGen || !playing) return;
      if (ev && (ev.error === 'canceled' || ev.error === 'interrupted')) return;
      idx++;
      updateProg();
      speakChunk();
    };
    speechSynthesis.speak(_utt);
    updateProg();
    highlightChunk(idx);
  }

  function togglePlay() {
    if (playing) {
      playing = false;
      paused = true;
      speechSynthesis.pause();
      playBtn.textContent = '▶';
    } else if (paused) {
      playing = true;
      paused = false;
      playBtn.textContent = '⏸';
      speechSynthesis.resume();
    } else {
      playing = true;
      playBtn.textContent = '⏸';
      speakChunk();
    }
  }

  function lumeStop() {
    speakGen++;
    playing = false;
    paused = false;
    idx = 0;
    speechSynthesis.cancel();
    if (playBtn) playBtn.textContent = '▶';
    clearHighlight();
    updateProg();
  }

  function updateProg() {
    if (prog) prog.textContent = chunks.length ? `${Math.min(idx + 1, chunks.length)}/${chunks.length}` : '';
  }

  function highlightChunk(i) {
    clearHighlight();
    const chunk = chunks[i];
    if (!chunk || chunk.length < 10) return;
    const walker = document.createTreeWalker(document.body, NodeFilter.SHOW_TEXT);
    const search = chunk.substring(0, 40).trim();
    let node;
    while ((node = walker.nextNode())) {
      if (node.textContent.includes(search)) {
        const span = document.createElement('mark');
        span.className = 'lume-hl';
        span.id = 'lume-hl-current';
        const range = document.createRange();
        const idxIn = node.textContent.indexOf(search);
        range.setStart(node, idxIn);
        range.setEnd(node, Math.min(idxIn + chunk.length, node.textContent.length));
        try {
          range.surroundContents(span);
          span.scrollIntoView({ block: 'center', behavior: 'smooth' });
        } catch (_) {}
        break;
      }
    }
  }

  function clearHighlight() {
    const existing = document.getElementById('lume-hl-current');
    if (existing && existing.parentNode) {
      const parent = existing.parentNode;
      while (existing.firstChild) parent.insertBefore(existing.firstChild, existing);
      parent.removeChild(existing);
    }
  }

  document.addEventListener('keydown', e => {
    if (e.ctrlKey && e.shiftKey && e.key === 'U') {
      e.preventDefault();
      togglePlay();
    }
  });

  chrome.runtime.onMessage.addListener((msg, _sender, sendResponse) => {
    if (msg.action === 'getVoices') {
      const names = allVoices.map(v =>
        v.name.replace(/^\S+ (?=\S+ )/, '').replace(/ Online$/, '').replace(/ \(Natural\)$/, '').replace(/ - .+/, '')
      );
      sendResponse({ voices: names });
    }
    if (msg.action === 'toggle') {
      togglePlay();
      sendResponse({ ok: true });
    }
    return true;
  });

  updateProg();
})();
