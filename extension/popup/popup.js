const STORE = 'lume_prefs';

const voiceSel  = document.getElementById('voiceSel');
const rateSel   = document.getElementById('rateSel');
const injectBtn = document.getElementById('injectBtn');
const voiceNote = document.getElementById('voiceNote');

chrome.storage.local.get(STORE, data => {
  if (data[STORE]?.rate) rateSel.value = data[STORE].rate;
});

chrome.tabs.query({ active: true, currentWindow: true }, tabs => {
  if (!tabs[0]) return;
  chrome.tabs.sendMessage(tabs[0].id, { action: 'getVoices' }, response => {
    if (chrome.runtime.lastError || !response?.voices?.length) {
      voiceSel.innerHTML = '<option value="">Set on page bar after activating</option>';
      if (voiceNote) voiceNote.textContent = 'Click "Read This Page" first to load voices.';
      return;
    }
    const voices = response.voices;
    chrome.storage.local.get(STORE, data => {
      const saved = data[STORE]?.voiceIdx || 0;
      voiceSel.innerHTML = '';
      voices.forEach((name, i) => voiceSel.add(new Option(name, i)));
      voiceSel.value = saved;
    });
  });
});

voiceSel.addEventListener('change', savePrefs);
rateSel.addEventListener('change', savePrefs);

function savePrefs() {
  const prefs = { rate: rateSel.value };
  const v = parseInt(voiceSel.value, 10);
  if (!isNaN(v)) prefs.voiceIdx = v;
  chrome.storage.local.set({ [STORE]: prefs });
}

// Inject or toggle Lume on the active tab (close popup only after async dispatch finishes)
injectBtn.addEventListener('click', () => {
  chrome.tabs.query({ active: true, currentWindow: true }, tabs => {
    if (!tabs || !tabs[0]) {
      window.close();
      return;
    }
    const tabId = tabs[0].id;
    chrome.tabs.sendMessage(tabId, { action: 'toggle' }, () => {
      if (chrome.runtime.lastError) {
        chrome.scripting.executeScript(
          {
            target: { tabId },
            files: ['content/content.js'],
          },
          () => window.close()
        );
      } else {
        window.close();
      }
    });
  });
});
