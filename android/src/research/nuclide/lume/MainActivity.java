package research.nuclide.lume;

import android.app.Activity;
import android.content.Intent;
import android.content.pm.PackageManager;
import android.content.pm.ResolveInfo;
import android.graphics.Color;
import android.media.AudioAttributes;
import android.media.AudioManager;
import android.net.Uri;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.provider.Settings;
import android.speech.tts.TextToSpeech;
import android.speech.tts.UtteranceProgressListener;
import android.speech.tts.Voice;
import android.util.Log;
import android.webkit.JavascriptInterface;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.ArrayList;
import java.util.Collections;
import java.util.Comparator;
import java.util.HashMap;
import java.util.HashSet;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.Set;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

public class MainActivity extends Activity {
    private static final String TAG = "LumeTTS";
    private static final int FILE_CHOOSER_REQ = 4101;
    private static final int[] VOICE_RETRY_DELAYS_MS = new int[] { 350, 1000, 2200, 3800 };
    private static final Pattern GOOGLE_VOICE_PATTERN = Pattern.compile(
        "^[a-z]{2,3}-[a-z]{2,3}-x-([a-z0-9]+)-(local|network)$",
        Pattern.CASE_INSENSITIVE
    );

    private final Object ttsLock = new Object();
    private final Handler mainHandler = new Handler(Looper.getMainLooper());
    private final Map<String, Voice> voiceMap = new HashMap<String, Voice>();
    private final List<String> fallbackEngineQueue = new ArrayList<String>();
    private final Set<String> triedEngines = new HashSet<String>();

    private WebView webView;
    private TextToSpeech tts;
    private volatile boolean ttsReady = false;
    private volatile boolean ttsInitializing = false;
    private volatile boolean pageLoaded = false;
    private volatile boolean destroyed = false;

    private String activeEnginePkg = "";
    private String activeEngineLabel = "";
    private String lastAppliedVoice = "";
    private String initError = "";
    private int installedEngineCount = 0;
    private int offlineVoiceCount = 0;
    private int totalVoiceCount = 0;
    private String cachedVoicesJson = "[]";
    private PendingSpeak pendingSpeak = null;

    private ValueCallback<Uri[]> filePathCallback;
    private String pendingSharedText = null;

    private static final class PendingSpeak {
        final String text;
        final String voiceName;
        final double rate;
        final double pitch;
        final double volume;
        final int gen;

        PendingSpeak(String text, String voiceName, double rate, double pitch, double volume, int gen) {
            this.text = text;
            this.voiceName = voiceName;
            this.rate = rate;
            this.pitch = pitch;
            this.volume = volume;
            this.gen = gen;
        }
    }

    private static final class VoiceProfileMeta {
        final String displayName;
        final String gender;

        VoiceProfileMeta(String displayName, String gender) {
            this.displayName = displayName;
            this.gender = gender;
        }
    }

    private static final Map<String, VoiceProfileMeta> KNOWN_GOOGLE_VOICES = buildKnownGoogleVoices();
    private static final String[] FALLBACK_FEMALE_NAMES = new String[] {
        "Clara", "Maya", "Elena", "Sofia", "Hannah", "Grace", "Nora", "Iris",
        "Naomi", "Lydia", "Audrey", "Stella", "Mila", "Aria", "Hazel", "Vera"
    };
    private static final String[] FALLBACK_MALE_NAMES = new String[] {
        "Owen", "Liam", "Ethan", "Lucas", "Nathan", "Caleb", "Oliver", "Arthur",
        "Henry", "Daniel", "Julian", "Marcus", "Isaac", "Leo", "Victor", "Adrian"
    };

    private static Map<String, VoiceProfileMeta> buildKnownGoogleVoices() {
        Map<String, VoiceProfileMeta> m = new HashMap<String, VoiceProfileMeta>();
        // English (US) - verified Android Google TTS voice codes
        m.put("en-us:iog", new VoiceProfileMeta("Claire", "Female"));
        m.put("en-us:iob", new VoiceProfileMeta("Maya", "Female"));
        m.put("en-us:sfg", new VoiceProfileMeta("Hannah", "Female"));
        m.put("en-us:tpc", new VoiceProfileMeta("Grace", "Female"));
        m.put("en-us:tpf", new VoiceProfileMeta("Nora", "Female"));
        m.put("en-us:hol", new VoiceProfileMeta("Ava", "Female"));
        m.put("en-us:iol", new VoiceProfileMeta("Owen", "Male"));
        m.put("en-us:iom", new VoiceProfileMeta("Liam", "Male"));
        m.put("en-us:tpd", new VoiceProfileMeta("Ethan", "Male"));
        m.put("en-us:msm00013", new VoiceProfileMeta("Lucas", "Male"));
        m.put("en-us:jmp", new VoiceProfileMeta("Caleb", "Male"));
        m.put("en-us:default", new VoiceProfileMeta("Claire", "Female"));

        // English (UK)
        m.put("en-gb:gba", new VoiceProfileMeta("Charlotte", "Female"));
        m.put("en-gb:gbc", new VoiceProfileMeta("Eleanor", "Female"));
        m.put("en-gb:gbg", new VoiceProfileMeta("Sophie", "Female"));
        m.put("en-gb:fis", new VoiceProfileMeta("Amelia", "Female"));
        m.put("en-gb:gbb", new VoiceProfileMeta("Oliver", "Male"));
        m.put("en-gb:gbd", new VoiceProfileMeta("Arthur", "Male"));
        m.put("en-gb:rjs", new VoiceProfileMeta("Henry", "Male"));
        m.put("en-gb:default", new VoiceProfileMeta("Charlotte", "Female"));

        // English (AU)
        m.put("en-au:aua", new VoiceProfileMeta("Ruby", "Female"));
        m.put("en-au:auc", new VoiceProfileMeta("Isla", "Female"));
        m.put("en-au:afh", new VoiceProfileMeta("Chloe", "Female"));
        m.put("en-au:aub", new VoiceProfileMeta("Jack", "Male"));
        m.put("en-au:aud", new VoiceProfileMeta("Lachlan", "Male"));
        m.put("en-au:default", new VoiceProfileMeta("Ruby", "Female"));

        // English (IN)
        m.put("en-in:ena", new VoiceProfileMeta("Priya", "Female"));
        m.put("en-in:enc", new VoiceProfileMeta("Ananya", "Female"));
        m.put("en-in:ahp", new VoiceProfileMeta("Meera", "Female"));
        m.put("en-in:cxx", new VoiceProfileMeta("Kavya", "Female"));
        m.put("en-in:end", new VoiceProfileMeta("Arjun", "Male"));
        m.put("en-in:ene", new VoiceProfileMeta("Rohan", "Male"));
        m.put("en-in:default", new VoiceProfileMeta("Priya", "Female"));

        // English (NG)
        m.put("en-ng:tfn", new VoiceProfileMeta("Amara", "Female"));
        m.put("en-ng:tfm", new VoiceProfileMeta("Chidi", "Male"));
        m.put("en-ng:default", new VoiceProfileMeta("Amara", "Female"));

        // French
        m.put("fr-fr:fra", new VoiceProfileMeta("Camille", "Female"));
        m.put("fr-fr:vlf", new VoiceProfileMeta("Celine", "Female"));
        m.put("fr-fr:frc", new VoiceProfileMeta("Lea", "Female"));
        m.put("fr-fr:frb", new VoiceProfileMeta("Hugo", "Male"));
        m.put("fr-fr:frd", new VoiceProfileMeta("Louis", "Male"));
        m.put("fr-ca:caa", new VoiceProfileMeta("Chloe", "Female"));
        m.put("fr-ca:cac", new VoiceProfileMeta("Amelie", "Female"));
        m.put("fr-ca:cab", new VoiceProfileMeta("Gabriel", "Male"));
        m.put("fr-ca:cad", new VoiceProfileMeta("Thomas", "Male"));

        // Italian
        m.put("it-it:itb", new VoiceProfileMeta("Giulia", "Female"));
        m.put("it-it:kda", new VoiceProfileMeta("Sofia", "Female"));
        m.put("it-it:itc", new VoiceProfileMeta("Marco", "Male"));
        m.put("it-it:itd", new VoiceProfileMeta("Luca", "Male"));

        // Spanish
        m.put("es-es:eea", new VoiceProfileMeta("Lucia", "Female"));
        m.put("es-es:eec", new VoiceProfileMeta("Carmen", "Female"));
        m.put("es-es:eed", new VoiceProfileMeta("Mateo", "Male"));
        m.put("es-es:eef", new VoiceProfileMeta("Javier", "Male"));
        m.put("es-us:sfb", new VoiceProfileMeta("Elena", "Female"));
        m.put("es-us:esd", new VoiceProfileMeta("Valeria", "Female"));
        m.put("es-us:esf", new VoiceProfileMeta("Diego", "Male"));
        m.put("es-us:esc", new VoiceProfileMeta("Carlos", "Male"));

        // German
        m.put("de-de:dea", new VoiceProfileMeta("Clara", "Female"));
        m.put("de-de:dec", new VoiceProfileMeta("Greta", "Female"));
        m.put("de-de:nfh", new VoiceProfileMeta("Lena", "Female"));
        m.put("de-de:deb", new VoiceProfileMeta("Lukas", "Male"));
        m.put("de-de:deg", new VoiceProfileMeta("Felix", "Male"));

        // Portuguese
        m.put("pt-br:pte", new VoiceProfileMeta("Beatriz", "Female"));
        m.put("pt-br:ptd", new VoiceProfileMeta("Camila", "Female"));
        m.put("pt-br:afs", new VoiceProfileMeta("Larissa", "Female"));
        m.put("pt-br:ptf", new VoiceProfileMeta("Rafael", "Male"));
        m.put("pt-br:ptc", new VoiceProfileMeta("Bruno", "Male"));

        // Japanese
        m.put("ja-jp:jab", new VoiceProfileMeta("Yuki", "Female"));
        m.put("ja-jp:htm", new VoiceProfileMeta("Hana", "Female"));
        m.put("ja-jp:jac", new VoiceProfileMeta("Kenji", "Male"));
        m.put("ja-jp:jad", new VoiceProfileMeta("Haruto", "Male"));

        // Korean
        m.put("ko-kr:ism", new VoiceProfileMeta("Jisoo", "Female"));
        m.put("ko-kr:kod", new VoiceProfileMeta("Sora", "Female"));
        m.put("ko-kr:koc", new VoiceProfileMeta("Minji", "Female"));
        m.put("ko-kr:koe", new VoiceProfileMeta("Minho", "Male"));
        m.put("ko-kr:kof", new VoiceProfileMeta("Jihoon", "Male"));

        // Mandarin & Cantonese
        m.put("cmn-cn:ccc", new VoiceProfileMeta("Mei", "Female"));
        m.put("cmn-cn:ccd", new VoiceProfileMeta("Lin", "Female"));
        m.put("cmn-cn:cce", new VoiceProfileMeta("Wei", "Male"));
        m.put("cmn-cn:ccf", new VoiceProfileMeta("Jun", "Male"));
        m.put("zh-cn:ccc", new VoiceProfileMeta("Mei", "Female"));
        m.put("zh-cn:cce", new VoiceProfileMeta("Wei", "Male"));
        m.put("yue-hk:yuc", new VoiceProfileMeta("Wing", "Female"));
        m.put("yue-hk:yud", new VoiceProfileMeta("Ho", "Male"));

        // Hindi, Catalan, Romanian, Norwegian
        m.put("hi-in:hia", new VoiceProfileMeta("Asha", "Female"));
        m.put("hi-in:hid", new VoiceProfileMeta("Diya", "Female"));
        m.put("hi-in:hie", new VoiceProfileMeta("Neha", "Female"));
        m.put("hi-in:hib", new VoiceProfileMeta("Vikram", "Male"));
        m.put("hi-in:hic", new VoiceProfileMeta("Kabir", "Male"));
        m.put("ca-es:caf", new VoiceProfileMeta("Laia", "Female"));
        m.put("ro-ro:vfv", new VoiceProfileMeta("Ioana", "Female"));
        m.put("nb-no:tmg", new VoiceProfileMeta("Ingrid", "Female"));
        m.put("nb-no:tfs", new VoiceProfileMeta("Astrid", "Female"));
        m.put("nb-no:cfl", new VoiceProfileMeta("Freja", "Female"));
        m.put("nb-no:cmj", new VoiceProfileMeta("Soren", "Male"));
        return m;
    }

    private static final class VoiceEntry {
        final Voice voice;
        final String id;
        final String localeTag;
        final String baseLocaleLabel;
        final String shortRegion;
        final boolean offline;
        final boolean notInstalled;
        final boolean isDefaultVoice;
        final boolean isGenericLanguageVoice;
        final int localePriority;
        final int quality;
        final int latency;
        final String shortCode;
        final String rawName;
        final String humanName;
        final String gender;

        VoiceEntry(
            Voice voice,
            String id,
            String localeTag,
            String baseLocaleLabel,
            String shortRegion,
            boolean offline,
            boolean notInstalled,
            boolean isDefaultVoice,
            boolean isGenericLanguageVoice,
            int localePriority,
            int quality,
            int latency,
            String shortCode,
            String rawName,
            String humanName,
            String gender
        ) {
            this.voice = voice;
            this.id = id;
            this.localeTag = localeTag;
            this.baseLocaleLabel = baseLocaleLabel;
            this.shortRegion = shortRegion;
            this.offline = offline;
            this.notInstalled = notInstalled;
            this.isDefaultVoice = isDefaultVoice;
            this.isGenericLanguageVoice = isGenericLanguageVoice;
            this.localePriority = localePriority;
            this.quality = quality;
            this.latency = latency;
            this.shortCode = shortCode;
            this.rawName = rawName;
            this.humanName = humanName;
            this.gender = gender;
        }
    }

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        setVolumeControlStream(AudioManager.STREAM_MUSIC);

        webView = new WebView(this);
        webView.setBackgroundColor(Color.parseColor("#F6F5F4"));
        WebSettings ws = webView.getSettings();
        ws.setJavaScriptEnabled(true);
        ws.setDomStorageEnabled(true);
        ws.setAllowFileAccess(true);
        ws.setAllowContentAccess(true);
        ws.setBlockNetworkLoads(true);
        ws.setMediaPlaybackRequiresUserGesture(false);

        webView.addJavascriptInterface(new LumeTTSBridge(), "LumeNativeTTS");
        webView.setWebViewClient(new WebViewClient() {
            @Override
            public void onPageFinished(WebView view, String url) {
                pageLoaded = true;
                deliverPendingSharedText();
                pushVoicesToWebView();
            }
        });
        webView.setWebChromeClient(new WebChromeClient() {
            @Override
            public boolean onShowFileChooser(
                WebView view,
                ValueCallback<Uri[]> callback,
                FileChooserParams params
            ) {
                if (filePathCallback != null) {
                    filePathCallback.onReceiveValue(null);
                }
                filePathCallback = callback;
                try {
                    Intent intent = params.createIntent();
                    startActivityForResult(intent, FILE_CHOOSER_REQ);
                    return true;
                } catch (Exception e) {
                    filePathCallback = null;
                    return false;
                }
            }
        });

        setContentView(webView);
        captureIncomingShare(getIntent());
        discoverInstalledEngines();
        initTtsEngine(null);
        webView.loadUrl("file:///android_asset/www/index.html");
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (destroyed) return;
        mainHandler.postDelayed(new Runnable() {
            @Override
            public void run() {
                if (destroyed) return;
                boolean needInit = false;
                synchronized (ttsLock) {
                    if (ttsReady && tts != null) {
                        int prevCount = totalVoiceCount;
                        String prevJson = cachedVoicesJson;
                        refreshVoiceCatalogLocked();
                        if (totalVoiceCount != prevCount || !prevJson.equals(cachedVoicesJson)) {
                            pushVoicesToWebView();
                        }
                    } else if (!ttsInitializing) {
                        needInit = true;
                    }
                }
                if (needInit) {
                    discoverInstalledEngines();
                    triedEngines.clear();
                    initTtsEngine(null);
                }
            }
        }, 250);
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        captureIncomingShare(intent);
        deliverPendingSharedText();
    }

    private void discoverInstalledEngines() {
        List<String> discovered = new ArrayList<String>();
        try {
            PackageManager pm = getPackageManager();
            Intent ttsIntent = new Intent(TextToSpeech.Engine.INTENT_ACTION_TTS_SERVICE);
            List<ResolveInfo> services = pm.queryIntentServices(ttsIntent, 0);
            if (services != null) {
                for (ResolveInfo ri : services) {
                    if (ri.serviceInfo != null && ri.serviceInfo.packageName != null) {
                        String pkg = ri.serviceInfo.packageName;
                        if (!discovered.contains(pkg)) {
                            discovered.add(pkg);
                        }
                    }
                }
            }
        } catch (Exception e) {
            Log.w(TAG, "queryIntentServices failed: " + e.getMessage());
        }

        // Prioritize Google Speech Services first among fallback engines if installed.
        Collections.sort(discovered, new Comparator<String>() {
            @Override
            public int compare(String a, String b) {
                boolean aGoogle = "com.google.android.tts".equals(a);
                boolean bGoogle = "com.google.android.tts".equals(b);
                if (aGoogle != bGoogle) return aGoogle ? -1 : 1;
                return a.compareTo(b);
            }
        });

        synchronized (ttsLock) {
            fallbackEngineQueue.clear();
            fallbackEngineQueue.addAll(discovered);
            installedEngineCount = discovered.size();
        }
        Log.i(TAG, "Discovered " + discovered.size() + " TTS service(s): " + discovered);
    }

    private void initTtsEngine(final String explicitEnginePkg) {
        if (destroyed) return;
        final String engineKey = (explicitEnginePkg == null || explicitEnginePkg.trim().isEmpty())
            ? "__default__"
            : explicitEnginePkg;

        final TextToSpeech oldTts;
        synchronized (ttsLock) {
            triedEngines.add(engineKey);
            oldTts = tts;
            tts = null;
            ttsReady = false;
            ttsInitializing = true;
            lastAppliedVoice = "";
            initError = "";
        }

        if (oldTts != null) {
            try { oldTts.stop(); } catch (Exception ignored) {}
            try { oldTts.shutdown(); } catch (Exception ignored) {}
        }

        final TextToSpeech[] holder = new TextToSpeech[1];
        TextToSpeech.OnInitListener listener = new TextToSpeech.OnInitListener() {
            @Override
            public void onInit(int status) {
                handleTtsInitResult(holder[0], explicitEnginePkg, status);
            }
        };

        try {
            if (explicitEnginePkg != null && !explicitEnginePkg.trim().isEmpty()) {
                Log.i(TAG, "Binding explicit TTS engine: " + explicitEnginePkg);
                holder[0] = new TextToSpeech(getApplicationContext(), listener, explicitEnginePkg);
            } else {
                Log.i(TAG, "Binding system default TTS engine");
                holder[0] = new TextToSpeech(getApplicationContext(), listener);
            }
            synchronized (ttsLock) {
                tts = holder[0];
            }
        } catch (Exception e) {
            Log.e(TAG, "TextToSpeech constructor failed: " + e.getMessage());
            handleTtsInitResult(null, explicitEnginePkg, TextToSpeech.ERROR);
        }
    }

    private void handleTtsInitResult(final TextToSpeech engineInstance, final String explicitPkg, int status) {
        if (destroyed) {
            if (engineInstance != null) {
                try { engineInstance.shutdown(); } catch (Exception ignored) {}
            }
            return;
        }

        PendingSpeak queued = null;
        int voiceCountAfterInit = 0;

        synchronized (ttsLock) {
            if (engineInstance != null && tts != null && engineInstance != tts) {
                // Stale callback from a previously replaced engine instance.
                try { engineInstance.shutdown(); } catch (Exception ignored) {}
                return;
            }
            ttsInitializing = false;

            if (status != TextToSpeech.SUCCESS || engineInstance == null) {
                initError = "TTS engine init failed (status=" + status + ")";
                Log.w(TAG, initError + " for engine=" + (explicitPkg == null ? "default" : explicitPkg));
            } else {
                tts = engineInstance;
                configureTtsInstanceLocked(engineInstance, explicitPkg);
                ttsReady = true;
                refreshVoiceCatalogLocked();
                voiceCountAfterInit = totalVoiceCount;
                queued = pendingSpeak;
                pendingSpeak = null;
                Log.i(
                    TAG,
                    "TTS ready: engine=" + activeEnginePkg + " voices=" + totalVoiceCount +
                    " offline=" + offlineVoiceCount
                );
            }
        }

        if (!ttsReady) {
            if (!tryNextFallbackEngine()) {
                PendingSpeak failedPending = null;
                synchronized (ttsLock) {
                    failedPending = pendingSpeak;
                    pendingSpeak = null;
                }
                pushVoicesToWebView();
                if (failedPending != null) {
                    notifyUtteranceError(failedPending.gen, "No Android TTS engine available");
                }
            }
            return;
        }

        pushVoicesToWebView();
        scheduleVoiceCatalogRetries(voiceCountAfterInit == 0);

        if (queued != null) {
            speakInternal(queued.text, queued.voiceName, queued.rate, queued.pitch, queued.volume, queued.gen);
        }
    }

    private void configureTtsInstanceLocked(TextToSpeech engine, String explicitPkg) {
        try {
            AudioAttributes attrs = new AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_MEDIA)
                .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH)
                .build();
            engine.setAudioAttributes(attrs);
        } catch (Exception ignored) {}

        // Merge any engines reported by TextToSpeech.getEngines() into fallback queue.
        try {
            List<TextToSpeech.EngineInfo> infos = engine.getEngines();
            if (infos != null) {
                if (infos.size() > installedEngineCount) {
                    installedEngineCount = infos.size();
                }
                String resolvedPkg = (explicitPkg != null && !explicitPkg.trim().isEmpty())
                    ? explicitPkg
                    : engine.getDefaultEngine();
                if (resolvedPkg != null) {
                    activeEnginePkg = resolvedPkg;
                    triedEngines.add(resolvedPkg);
                }
                for (TextToSpeech.EngineInfo info : infos) {
                    if (info != null && info.name != null) {
                        if (info.name.equals(activeEnginePkg) && info.label != null) {
                            activeEngineLabel = info.label;
                        }
                        if (!fallbackEngineQueue.contains(info.name)) {
                            fallbackEngineQueue.add(info.name);
                        }
                    }
                }
            }
        } catch (Exception ignored) {}

        if (activeEnginePkg == null || activeEnginePkg.isEmpty()) {
            try {
                String defEng = engine.getDefaultEngine();
                if (defEng != null) activeEnginePkg = defEng;
            } catch (Exception ignored) {}
        }

        // Gently establish a sensible default locale without breaking non-English devices.
        try {
            Locale devLoc = Locale.getDefault();
            int avail = (devLoc != null) ? engine.isLanguageAvailable(devLoc) : TextToSpeech.LANG_NOT_SUPPORTED;
            if (avail >= TextToSpeech.LANG_AVAILABLE) {
                engine.setLanguage(devLoc);
            } else if (engine.isLanguageAvailable(Locale.US) >= TextToSpeech.LANG_AVAILABLE) {
                engine.setLanguage(Locale.US);
            } else if (engine.isLanguageAvailable(Locale.ENGLISH) >= TextToSpeech.LANG_AVAILABLE) {
                engine.setLanguage(Locale.ENGLISH);
            }
        } catch (Exception ignored) {}

        engine.setOnUtteranceProgressListener(new UtteranceProgressListener() {
            @Override
            public void onStart(String utteranceId) {}

            @Override
            public void onDone(String utteranceId) {
                notifyUtteranceDone(utteranceId);
            }

            @Override
            @SuppressWarnings("deprecation")
            public void onError(String utteranceId) {
                notifyUtteranceErrorById(utteranceId, "Android TTS playback error");
            }

            @Override
            public void onError(String utteranceId, int errorCode) {
                notifyUtteranceErrorById(utteranceId, "Android TTS error (" + errorCode + ")");
            }
        });
    }

    private boolean tryNextFallbackEngine() {
        String nextPkg = null;
        synchronized (ttsLock) {
            for (String cand : fallbackEngineQueue) {
                if (cand != null && !cand.trim().isEmpty() && !triedEngines.contains(cand)) {
                    nextPkg = cand;
                    break;
                }
            }
        }
        if (nextPkg != null) {
            Log.i(TAG, "Trying fallback TTS engine: " + nextPkg);
            initTtsEngine(nextPkg);
            return true;
        }
        return false;
    }

    private void scheduleVoiceCatalogRetries(final boolean currentlyEmpty) {
        // Google Speech Services refreshes its TtsMetadataCache asynchronously (~500-2000 ms on cold start).
        int[] delays = currentlyEmpty ? VOICE_RETRY_DELAYS_MS : new int[] { 1200, 2600 };
        for (int i = 0; i < delays.length; i++) {
            final int attemptIndex = i;
            final boolean isFallbackTrigger = currentlyEmpty && (i == 2);
            mainHandler.postDelayed(new Runnable() {
                @Override
                public void run() {
                    if (destroyed) return;
                    boolean changed = false;
                    boolean stillEmpty = false;
                    synchronized (ttsLock) {
                        if (!ttsReady || tts == null) return;
                        String prevJson = cachedVoicesJson;
                        int prevTotal = totalVoiceCount;
                        refreshVoiceCatalogLocked();
                        changed = (totalVoiceCount != prevTotal) || !prevJson.equals(cachedVoicesJson);
                        stillEmpty = (totalVoiceCount == 0);
                    }
                    if (changed) {
                        Log.i(
                            TAG,
                            "Voice catalog updated on retry #" + (attemptIndex + 1) +
                            ": voices=" + totalVoiceCount + " offline=" + offlineVoiceCount
                        );
                        pushVoicesToWebView();
                    } else if (stillEmpty && isFallbackTrigger) {
                        Log.w(TAG, "Active TTS engine still has 0 voices after retry; checking fallback engines");
                        tryNextFallbackEngine();
                    }
                }
            }, delays[i]);
        }
    }

    private static int computeLocalePriority(Locale loc, Locale deviceLocale) {
        if (loc == null) return 90;
        String lang = safeLower(loc.getLanguage());
        String country = safeUpper(loc.getCountry());
        String devLang = (deviceLocale != null) ? safeLower(deviceLocale.getLanguage()) : "en";
        String devCountry = (deviceLocale != null) ? safeUpper(deviceLocale.getCountry()) : "US";

        if (lang.equals(devLang) && !devCountry.isEmpty() && country.equals(devCountry)) return 0;
        if (lang.equals(devLang)) return 1;
        if ("en".equals(lang)) {
            if ("US".equals(country)) return 2;
            if ("GB".equals(country)) return 3;
            if ("AU".equals(country)) return 4;
            if ("CA".equals(country)) return 5;
            return 6;
        }
        return 20;
    }

    private static String formatLocaleName(Locale loc) {
        if (loc == null) return "System";
        String langName = loc.getDisplayLanguage(Locale.ENGLISH);
        if (langName == null || langName.trim().isEmpty()) {
            langName = loc.getLanguage();
        }
        if (langName != null && langName.length() > 0) {
            langName = Character.toUpperCase(langName.charAt(0)) + langName.substring(1);
        }
        String country = safeUpper(loc.getCountry());
        if ("GB".equals(country)) country = "UK";
        if (country != null && !country.isEmpty()) {
            return langName + " (" + country + ")";
        }
        return langName;
    }

    private static String formatShortRegion(Locale loc) {
        if (loc == null) return "System";
        String lang = safeLower(loc.getLanguage());
        String country = safeUpper(loc.getCountry());
        if ("GB".equals(country)) country = "UK";
        if ("en".equals(lang)) {
            return country.isEmpty() ? "English" : country;
        }
        String langName = loc.getDisplayLanguage(Locale.ENGLISH);
        if (langName == null || langName.trim().isEmpty()) langName = lang;
        if (langName.length() > 0) {
            langName = Character.toUpperCase(langName.charAt(0)) + langName.substring(1);
        }
        return country.isEmpty() ? langName : (langName + " " + country);
    }

    private static VoiceProfileMeta resolveVoiceMeta(String rawName, Locale loc, Set<String> feats) {
        String lowRaw = safeLower(rawName);
        String locPrefix = "";
        if (loc != null) {
            String lang = safeLower(loc.getLanguage());
            String country = safeLower(loc.getCountry());
            locPrefix = country.isEmpty() ? lang : (lang + "-" + country);
        }

        String code = "";
        Matcher m = GOOGLE_VOICE_PATTERN.matcher(rawName == null ? "" : rawName);
        if (m.matches()) {
            code = safeLower(m.group(1));
        }

        if (!locPrefix.isEmpty() && !code.isEmpty()) {
            VoiceProfileMeta exact = KNOWN_GOOGLE_VOICES.get(locPrefix + ":" + code);
            if (exact != null) return exact;
            if (code.startsWith("msm")) {
                return new VoiceProfileMeta("Lucas", "Male");
            }
        }
        if (lowRaw.endsWith("-language") && !locPrefix.isEmpty()) {
            VoiceProfileMeta defMeta = KNOWN_GOOGLE_VOICES.get(locPrefix + ":default");
            if (defMeta != null) return defMeta;
        }

        // Check Android Voice.getFeatures() and raw name for explicit gender hints from OEM engines.
        String inferredGender = "";
        if (feats != null) {
            for (String f : feats) {
                String fl = safeLower(f);
                if (fl.contains("female") || fl.contains("woman")) {
                    inferredGender = "Female";
                    break;
                }
                if (fl.contains("male") || fl.contains("man")) {
                    inferredGender = "Male";
                    break;
                }
            }
        }
        if (inferredGender.isEmpty()) {
            if (lowRaw.contains("female") || lowRaw.contains("woman") || lowRaw.contains("_f_") || lowRaw.endsWith("-f")) {
                inferredGender = "Female";
            } else if (lowRaw.contains("male") || lowRaw.contains("man") || lowRaw.contains("_m_") || lowRaw.endsWith("-m")) {
                inferredGender = "Male";
            } else {
                // Deterministic stable gender assignment for unknown regional codes
                int h = Math.abs(lowRaw.hashCode());
                inferredGender = (h % 2 == 0) ? "Female" : "Male";
            }
        }

        // Preserve clean human names from third-party engines (e.g. "Samantha", "Daniel"); replace cryptic IDs.
        boolean looksCryptic = m.matches() || lowRaw.contains("-x-") || lowRaw.endsWith("-language") ||
            lowRaw.contains("local") || lowRaw.contains("network") || rawName.length() > 22;
        if (!looksCryptic && rawName != null && !rawName.trim().isEmpty()) {
            String clean = rawName.trim().replace('_', ' ');
            clean = Character.toUpperCase(clean.charAt(0)) + clean.substring(1);
            return new VoiceProfileMeta(clean, inferredGender);
        }

        int idx = Math.abs((locPrefix + ":" + lowRaw).hashCode());
        String[] pool = "Male".equals(inferredGender) ? FALLBACK_MALE_NAMES : FALLBACK_FEMALE_NAMES;
        return new VoiceProfileMeta(pool[idx % pool.length], inferredGender);
    }

    private static String safeLower(String s) {
        return s == null ? "" : s.toLowerCase(Locale.US);
    }

    private static String safeUpper(String s) {
        return s == null ? "" : s.toUpperCase(Locale.US);
    }

    private void refreshVoiceCatalogLocked() {
        voiceMap.clear();
        JSONArray arr = new JSONArray();
        int offlineCount = 0;

        if (tts == null || !ttsReady) {
            cachedVoicesJson = "[]";
            totalVoiceCount = 0;
            offlineVoiceCount = 0;
            return;
        }

        Locale deviceLocale = Locale.getDefault();
        if (deviceLocale == null) deviceLocale = Locale.US;

        Voice defaultVoice = null;
        try {
            defaultVoice = tts.getDefaultVoice();
        } catch (Exception ignored) {}

        Set<Voice> rawVoices = null;
        try {
            rawVoices = tts.getVoices();
        } catch (Exception e) {
            Log.w(TAG, "tts.getVoices() threw: " + e.getMessage());
        }

        List<VoiceEntry> installedEntries = new ArrayList<VoiceEntry>();
        List<VoiceEntry> allEntries = new ArrayList<VoiceEntry>();

        if (rawVoices != null && !rawVoices.isEmpty()) {
            for (Voice v : rawVoices) {
                if (v == null || v.getName() == null || v.getName().trim().isEmpty()) continue;
                Locale loc = v.getLocale();
                Set<String> feats = null;
                try {
                    feats = v.getFeatures();
                } catch (Exception ignored) {}

                boolean notInstalled = (feats != null && feats.contains(TextToSpeech.Engine.KEY_FEATURE_NOT_INSTALLED));
                boolean offline = !v.isNetworkConnectionRequired();
                boolean isDefault = (defaultVoice != null && v.getName().equals(defaultVoice.getName()));
                String rawName = v.getName();
                boolean isGenericLang = rawName.toLowerCase(Locale.US).endsWith("-language");

                String shortCode = "";
                Matcher m = GOOGLE_VOICE_PATTERN.matcher(rawName);
                if (m.matches()) {
                    shortCode = m.group(1).toUpperCase(Locale.US);
                }
                VoiceProfileMeta meta = resolveVoiceMeta(rawName, loc, feats);

                VoiceEntry entry = new VoiceEntry(
                    v,
                    rawName,
                    loc != null ? loc.toLanguageTag() : "en-US",
                    formatLocaleName(loc),
                    formatShortRegion(loc),
                    offline,
                    notInstalled,
                    isDefault,
                    isGenericLang,
                    computeLocalePriority(loc, deviceLocale),
                    v.getQuality(),
                    v.getLatency(),
                    shortCode,
                    rawName,
                    meta.displayName,
                    meta.gender
                );
                allEntries.add(entry);
                if (!notInstalled) {
                    installedEntries.add(entry);
                }
            }
        }

        // Fallback if an OEM engine erroneously tags every single voice as notInstalled.
        List<VoiceEntry> chosen = !installedEntries.isEmpty() ? installedEntries : allEntries;

        // Tier 2: Check tts.getDefaultVoice() if getVoices() returned null/empty.
        if (chosen.isEmpty() && defaultVoice != null && defaultVoice.getName() != null) {
            Locale loc = defaultVoice.getLocale();
            VoiceProfileMeta defMeta = resolveVoiceMeta(defaultVoice.getName(), loc, null);
            chosen.add(new VoiceEntry(
                defaultVoice,
                defaultVoice.getName(),
                loc != null ? loc.toLanguageTag() : "en-US",
                formatLocaleName(loc),
                formatShortRegion(loc),
                !defaultVoice.isNetworkConnectionRequired(),
                false,
                true,
                false,
                computeLocalePriority(loc, deviceLocale),
                defaultVoice.getQuality(),
                defaultVoice.getLatency(),
                "",
                defaultVoice.getName(),
                defMeta.displayName,
                defMeta.gender
            ));
        }

        if (!chosen.isEmpty()) {
            // Track locales that already have specific offline voices so redundant *-language aliases are skipped.
            Set<String> localesWithNamedOffline = new HashSet<String>();
            for (VoiceEntry ve : chosen) {
                if (ve.offline && !ve.isGenericLanguageVoice) {
                    localesWithNamedOffline.add(safeLower(ve.localeTag));
                }
            }

            Collections.sort(chosen, new Comparator<VoiceEntry>() {
                @Override
                public int compare(VoiceEntry a, VoiceEntry b) {
                    if (a.offline != b.offline) return a.offline ? -1 : 1;
                    if (a.localePriority != b.localePriority) return a.localePriority - b.localePriority;
                    if (a.isDefaultVoice != b.isDefaultVoice) return a.isDefaultVoice ? -1 : 1;
                    if (a.isGenericLanguageVoice != b.isGenericLanguageVoice) {
                        return a.isGenericLanguageVoice ? 1 : -1;
                    }
                    if (!a.gender.equals(b.gender)) return "Female".equals(a.gender) ? -1 : 1;
                    if (a.quality != b.quality) return b.quality - a.quality;
                    if (a.latency != b.latency) return a.latency - b.latency;
                    return a.humanName.compareTo(b.humanName);
                }
            });

            // Keep device-language + English voices generous, and up to 2 offline voices per other locale
            // so the Android picker stays snappy and uncluttered even when 400+ voices exist.
            Map<String, Integer> perLocaleCounters = new LinkedHashMap<String, Integer>();
            Map<String, Integer> usedDisplayNames = new HashMap<String, Integer>();
            int primaryOfflineAdded = 0;
            int primaryOnlineAdded = 0;

            for (VoiceEntry ve : chosen) {
                if (ve.isGenericLanguageVoice && localesWithNamedOffline.contains(safeLower(ve.localeTag))) {
                    continue;
                }
                boolean isPrimaryLang = ve.localePriority <= 6;
                String locKey = ve.baseLocaleLabel + "|" + (ve.offline ? "off" : "on");
                int seen = perLocaleCounters.containsKey(locKey) ? perLocaleCounters.get(locKey) : 0;

                if (isPrimaryLang) {
                    if (ve.offline) {
                        if (primaryOfflineAdded >= 60) continue;
                        primaryOfflineAdded++;
                    } else {
                        if (primaryOnlineAdded >= 12) continue;
                        primaryOnlineAdded++;
                    }
                } else {
                    if (!ve.offline) continue;
                    if (seen >= 2) continue;
                }

                seen++;
                perLocaleCounters.put(locKey, seen);

                String nameKey = ve.humanName + "|" + ve.shortRegion + "|" + ve.gender + "|" + (ve.offline ? "off" : "on");
                int dupCount = usedDisplayNames.containsKey(nameKey) ? usedDisplayNames.get(nameKey) : 0;
                dupCount++;
                usedDisplayNames.put(nameKey, dupCount);

                String cleanName = dupCount > 1 ? (ve.humanName + " " + dupCount) : ve.humanName;
                String modeSuffix = ve.offline ? "" : ", Online";
                String label = cleanName + " (" + ve.gender + ", " + ve.shortRegion + modeSuffix + ")";

                try {
                    JSONObject obj = new JSONObject();
                    obj.put("name", ve.id);
                    obj.put("displayName", cleanName);
                    obj.put("gender", ve.gender);
                    obj.put("label", label);
                    obj.put("lang", ve.localeTag);
                    obj.put("region", ve.shortRegion);
                    obj.put("local", ve.offline);
                    obj.put("quality", ve.quality);
                    obj.put("engine", activeEnginePkg);
                    arr.put(obj);
                    voiceMap.put(ve.id, ve.voice);
                    if (ve.offline) offlineCount++;
                } catch (Exception ignored) {}
            }
        }

        // Tier 3 & 4: Fallback to getAvailableLanguages() and isLanguageAvailable() probing
        // for OEM engines (Samsung/Pico/eSpeak) that return empty getVoices() despite working speech.
        if (arr.length() == 0) {
            List<Locale> availableLocales = new ArrayList<Locale>();
            Set<String> seenTags = new HashSet<String>();
            try {
                Set<Locale> langs = tts.getAvailableLanguages();
                if (langs != null) {
                    for (Locale loc : langs) {
                        if (loc == null) continue;
                        String tag = loc.toLanguageTag();
                        if (!seenTags.contains(tag)) {
                            seenTags.add(tag);
                            availableLocales.add(loc);
                        }
                    }
                }
            } catch (Exception ignored) {}

            Locale[] probes = new Locale[] {
                deviceLocale,
                Locale.US,
                Locale.UK,
                Locale.CANADA,
                new Locale("en", "AU"),
                new Locale("en", "IN"),
                Locale.ENGLISH
            };
            for (Locale probe : probes) {
                if (probe == null) continue;
                String tag = probe.toLanguageTag();
                if (seenTags.contains(tag)) continue;
                try {
                    int rc = tts.isLanguageAvailable(probe);
                    if (rc >= TextToSpeech.LANG_AVAILABLE) {
                        seenTags.add(tag);
                        availableLocales.add(probe);
                    }
                } catch (Exception ignored) {}
            }

            final Locale finalDevLocale = deviceLocale;
            Collections.sort(availableLocales, new Comparator<Locale>() {
                @Override
                public int compare(Locale a, Locale b) {
                    int pa = computeLocalePriority(a, finalDevLocale);
                    int pb = computeLocalePriority(b, finalDevLocale);
                    if (pa != pb) return pa - pb;
                    return a.toLanguageTag().compareTo(b.toLanguageTag());
                }
            });

            for (Locale loc : availableLocales) {
                String tag = loc.toLanguageTag();
                VoiceProfileMeta meta = resolveVoiceMeta(tag + "-language", loc, null);
                String shortReg = formatShortRegion(loc);
                try {
                    JSONObject obj = new JSONObject();
                    obj.put("name", "locale:" + tag);
                    obj.put("displayName", meta.displayName);
                    obj.put("gender", meta.gender);
                    obj.put("label", meta.displayName + " (" + meta.gender + ", " + shortReg + ")");
                    obj.put("lang", tag);
                    obj.put("region", shortReg);
                    obj.put("local", true);
                    obj.put("quality", Voice.QUALITY_NORMAL);
                    obj.put("engine", activeEnginePkg);
                    arr.put(obj);
                    offlineCount++;
                } catch (Exception ignored) {}
            }
        }

        cachedVoicesJson = arr.toString();
        totalVoiceCount = arr.length();
        offlineVoiceCount = offlineCount;
    }

    private String buildDiagnosticsJsonLocked() {
        JSONObject obj = new JSONObject();
        try {
            obj.put("ready", ttsReady);
            obj.put("initializing", ttsInitializing);
            obj.put("engine", activeEnginePkg == null ? "" : activeEnginePkg);
            obj.put("engineLabel", activeEngineLabel == null ? "" : activeEngineLabel);
            obj.put("engineCount", installedEngineCount);
            obj.put("voiceCount", totalVoiceCount);
            obj.put("offlineCount", offlineVoiceCount);
            obj.put("error", initError == null ? "" : initError);
        } catch (Exception ignored) {}
        return obj.toString();
    }

    private void pushVoicesToWebView() {
        if (destroyed || webView == null) return;
        final String voicesJson;
        final String diagJson;
        synchronized (ttsLock) {
            voicesJson = cachedVoicesJson;
            diagJson = buildDiagnosticsJsonLocked();
        }
        webView.post(new Runnable() {
            @Override
            public void run() {
                if (destroyed || webView == null) return;
                String js =
                    "(function(){" +
                    "if(typeof window.__onLumeAndroidVoices==='function'){" +
                    "window.__onLumeAndroidVoices(" + voicesJson + "," + diagJson + ");" +
                    "}else if(typeof window.onvoiceschanged==='function'){" +
                    "window.onvoiceschanged();" +
                    "}" +
                    "})();";
                webView.evaluateJavascript(js, null);
            }
        });
    }

    private void captureIncomingShare(Intent intent) {
        if (intent != null && Intent.ACTION_SEND.equals(intent.getAction())) {
            String shared = intent.getStringExtra(Intent.EXTRA_TEXT);
            if (shared != null && !shared.trim().isEmpty()) {
                pendingSharedText = shared;
            }
        }
    }

    private void deliverPendingSharedText() {
        if (pendingSharedText == null || webView == null) return;
        final String text = pendingSharedText;
        pendingSharedText = null;
        final String escaped = JSONObject.quote(text);
        webView.post(new Runnable() {
            @Override
            public void run() {
                if (destroyed || webView == null) return;
                webView.evaluateJavascript(
                    "(function(){var e=document.getElementById('editor');if(e){e.value=" + escaped + ";}})();",
                    null
                );
            }
        });
    }

    private void notifyUtteranceDone(final String utteranceId) {
        if (destroyed || webView == null || utteranceId == null) return;
        final String gen = utteranceId.replace("lume_", "");
        webView.post(new Runnable() {
            @Override
            public void run() {
                if (destroyed || webView == null) return;
                webView.evaluateJavascript(
                    "if(window.__onLumeNativeDone){window.__onLumeNativeDone(" + JSONObject.quote(gen) + ");}",
                    null
                );
            }
        });
    }

    private void notifyUtteranceErrorById(final String utteranceId, final String message) {
        int gen = -1;
        if (utteranceId != null) {
            try {
                gen = Integer.parseInt(utteranceId.replace("lume_", ""));
            } catch (Exception ignored) {}
        }
        notifyUtteranceError(gen, message);
    }

    private void notifyUtteranceError(final int gen, final String message) {
        if (destroyed || webView == null) return;
        webView.post(new Runnable() {
            @Override
            public void run() {
                if (destroyed || webView == null) return;
                String js =
                    "(function(){" +
                    "if(typeof window.__onLumeNativeError==='function'){" +
                    "window.__onLumeNativeError(" + gen + "," + JSONObject.quote(message == null ? "" : message) + ");" +
                    "}else if(typeof window.__onLumeNativeDone==='function'){" +
                    "window.__onLumeNativeDone(" + JSONObject.quote(String.valueOf(gen)) + ");" +
                    "}" +
                    "})();";
                webView.evaluateJavascript(js, null);
            }
        });
    }

    private void speakInternal(String text, String voiceName, double rate, double pitch, double volume, int gen) {
        if (text == null || text.trim().isEmpty()) {
            notifyUtteranceDone("lume_" + gen);
            return;
        }

        int rc = TextToSpeech.ERROR;
        boolean queuedForInit = false;

        synchronized (ttsLock) {
            if (!ttsReady || tts == null) {
                if (ttsInitializing) {
                    pendingSpeak = new PendingSpeak(text, voiceName, rate, pitch, volume, gen);
                    queuedForInit = true;
                }
            } else {
                try {
                    applyRequestedVoiceLocked(voiceName);
                    tts.setSpeechRate((float) Math.max(0.4, Math.min(2.5, rate)));
                    tts.setPitch((float) Math.max(0.5, Math.min(2.0, pitch)));

                    Bundle params = new Bundle();
                    float clampedVol = (float) Math.max(0.0, Math.min(1.0, volume));
                    params.putFloat(TextToSpeech.Engine.KEY_PARAM_VOLUME, clampedVol);

                    rc = tts.speak(text, TextToSpeech.QUEUE_FLUSH, params, "lume_" + gen);
                    if (rc != TextToSpeech.SUCCESS) {
                        // Retry once with default locale in case the selected voice failed offline.
                        lastAppliedVoice = "";
                        Locale devLoc = Locale.getDefault();
                        if (devLoc != null && tts.isLanguageAvailable(devLoc) >= TextToSpeech.LANG_AVAILABLE) {
                            tts.setLanguage(devLoc);
                        } else {
                            tts.setLanguage(Locale.US);
                        }
                        rc = tts.speak(text, TextToSpeech.QUEUE_FLUSH, params, "lume_" + gen);
                    }
                } catch (Exception e) {
                    Log.w(TAG, "tts.speak exception: " + e.getMessage());
                    rc = TextToSpeech.ERROR;
                }
            }
        }

        if (!queuedForInit && rc != TextToSpeech.SUCCESS) {
            notifyUtteranceError(gen, "Android TTS voice unavailable");
        }
    }

    private void applyRequestedVoiceLocked(String voiceName) {
        if (tts == null || voiceName == null || voiceName.trim().isEmpty() || "default".equals(voiceName)) {
            return;
        }
        if (voiceName.equals(lastAppliedVoice)) {
            return;
        }

        if (voiceName.startsWith("locale:")) {
            String tag = voiceName.substring("locale:".length());
            Locale loc = Locale.forLanguageTag(tag);
            if (loc != null) {
                tts.setLanguage(loc);
                lastAppliedVoice = voiceName;
            }
            return;
        }

        Voice target = voiceMap.get(voiceName);
        if (target == null) {
            refreshVoiceCatalogLocked();
            target = voiceMap.get(voiceName);
        }
        if (target != null) {
            int setRc = tts.setVoice(target);
            if (setRc == TextToSpeech.SUCCESS) {
                lastAppliedVoice = voiceName;
            } else if (target.getLocale() != null) {
                tts.setLanguage(target.getLocale());
                lastAppliedVoice = "";
            }
        }
    }

    @Override
    protected void onActivityResult(int requestCode, int resultCode, Intent data) {
        if (requestCode == FILE_CHOOSER_REQ) {
            if (filePathCallback != null) {
                Uri[] results = WebChromeClient.FileChooserParams.parseResult(resultCode, data);
                filePathCallback.onReceiveValue(results);
                filePathCallback = null;
            }
            return;
        }
        super.onActivityResult(requestCode, resultCode, data);
    }

    @Override
    @SuppressWarnings("deprecation")
    public void onBackPressed() {
        if (webView != null && webView.canGoBack()) {
            webView.goBack();
            return;
        }
        super.onBackPressed();
    }

    @Override
    protected void onDestroy() {
        destroyed = true;
        mainHandler.removeCallbacksAndMessages(null);
        final TextToSpeech toShutdown;
        synchronized (ttsLock) {
            toShutdown = tts;
            tts = null;
            ttsReady = false;
            ttsInitializing = false;
            pendingSpeak = null;
            voiceMap.clear();
        }
        if (toShutdown != null) {
            try { toShutdown.stop(); } catch (Exception ignored) {}
            try { toShutdown.shutdown(); } catch (Exception ignored) {}
        }
        super.onDestroy();
    }

    public class LumeTTSBridge {
        @JavascriptInterface
        public String getVoices() {
            synchronized (ttsLock) {
                if (ttsReady && tts != null && totalVoiceCount == 0) {
                    refreshVoiceCatalogLocked();
                }
                return cachedVoicesJson;
            }
        }

        @JavascriptInterface
        public String refreshVoices() {
            boolean needReinit = false;
            String json;
            synchronized (ttsLock) {
                if (ttsReady && tts != null) {
                    refreshVoiceCatalogLocked();
                    json = cachedVoicesJson;
                } else {
                    needReinit = !ttsInitializing;
                    json = cachedVoicesJson;
                }
            }
            if (needReinit) {
                mainHandler.post(new Runnable() {
                    @Override
                    public void run() {
                        discoverInstalledEngines();
                        triedEngines.clear();
                        initTtsEngine(null);
                    }
                });
            } else {
                pushVoicesToWebView();
            }
            return json;
        }

        @JavascriptInterface
        public String getDiagnostics() {
            synchronized (ttsLock) {
                return buildDiagnosticsJsonLocked();
            }
        }

        @JavascriptInterface
        public void speak(String text, String voiceName, double rate, double pitch, int gen) {
            speakInternal(text, voiceName, rate, pitch, 1.0, gen);
        }

        @JavascriptInterface
        public void speak(String text, String voiceName, double rate, double pitch, double volume, int gen) {
            speakInternal(text, voiceName, rate, pitch, volume, gen);
        }

        @JavascriptInterface
        public void stop() {
            synchronized (ttsLock) {
                pendingSpeak = null;
                if (tts != null) {
                    try { tts.stop(); } catch (Exception ignored) {}
                }
            }
        }

        @JavascriptInterface
        public boolean openTtsSettings() {
            final Intent[] candidates = new Intent[] {
                new Intent("com.android.settings.TTS_SETTINGS"),
                new Intent(TextToSpeech.Engine.ACTION_INSTALL_TTS_DATA),
                new Intent(Settings.ACTION_ACCESSIBILITY_SETTINGS)
            };
            for (Intent intent : candidates) {
                try {
                    intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                    startActivity(intent);
                    return true;
                } catch (Exception ignored) {}
            }
            return false;
        }

        @JavascriptInterface
        public boolean installTtsData() {
            try {
                Intent intent = new Intent(TextToSpeech.Engine.ACTION_INSTALL_TTS_DATA);
                intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK);
                startActivity(intent);
                return true;
            } catch (Exception ignored) {
                return openTtsSettings();
            }
        }
    }
}
