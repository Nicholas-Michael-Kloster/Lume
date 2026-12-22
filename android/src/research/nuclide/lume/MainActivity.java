package research.nuclide.lume;

import android.app.Activity;
import android.content.Intent;
import android.graphics.Color;
import android.net.Uri;
import android.os.Bundle;
import android.speech.tts.TextToSpeech;
import android.speech.tts.UtteranceProgressListener;
import android.speech.tts.Voice;
import android.webkit.JavascriptInterface;
import android.webkit.ValueCallback;
import android.webkit.WebChromeClient;
import android.webkit.WebSettings;
import android.webkit.WebView;
import android.webkit.WebViewClient;

import org.json.JSONArray;
import org.json.JSONObject;

import java.util.Locale;
import java.util.Set;

public class MainActivity extends Activity implements TextToSpeech.OnInitListener {
    private static final int FILE_CHOOSER_REQ = 4101;
    private WebView webView;
    private TextToSpeech tts;
    private boolean ttsReady = false;
    private ValueCallback<Uri[]> filePathCallback;
    private String pendingSharedText = null;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        tts = new TextToSpeech(getApplicationContext(), this);

        webView = new WebView(this);
        webView.setBackgroundColor(Color.parseColor("#111322"));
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
                deliverPendingSharedText();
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
        webView.loadUrl("file:///android_asset/www/index.html");
    }

    @Override
    protected void onNewIntent(Intent intent) {
        super.onNewIntent(intent);
        setIntent(intent);
        captureIncomingShare(intent);
        deliverPendingSharedText();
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
                webView.evaluateJavascript(
                    "(function(){var e=document.getElementById('editor');if(e){e.value=" + escaped + ";}})();",
                    null
                );
            }
        });
    }

    @Override
    public void onInit(int status) {
        if (status == TextToSpeech.SUCCESS && tts != null) {
            tts.setLanguage(Locale.US);
            tts.setOnUtteranceProgressListener(new UtteranceProgressListener() {
                @Override
                public void onStart(String utteranceId) {}

                @Override
                public void onDone(String utteranceId) {
                    notifyUtteranceDone(utteranceId);
                }

                @Override
                public void onError(String utteranceId) {
                    notifyUtteranceDone(utteranceId);
                }
            });
            ttsReady = true;
            if (webView != null) {
                webView.post(new Runnable() {
                    @Override
                    public void run() {
                        webView.evaluateJavascript(
                            "if(typeof window.onvoiceschanged==='function'){window.onvoiceschanged();}",
                            null
                        );
                    }
                });
            }
        }
    }

    private void notifyUtteranceDone(final String utteranceId) {
        if (webView == null || utteranceId == null) return;
        final String gen = utteranceId.replace("lume_", "");
        webView.post(new Runnable() {
            @Override
            public void run() {
                webView.evaluateJavascript(
                    "if(window.__onLumeNativeDone){window.__onLumeNativeDone(" + JSONObject.quote(gen) + ");}",
                    null
                );
            }
        });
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
    public void onBackPressed() {
        if (webView != null && webView.canGoBack()) {
            webView.goBack();
            return;
        }
        super.onBackPressed();
    }

    @Override
    protected void onDestroy() {
        if (tts != null) {
            tts.stop();
            tts.shutdown();
            tts = null;
        }
        super.onDestroy();
    }

    public class LumeTTSBridge {
        @JavascriptInterface
        public String getVoices() {
            JSONArray arr = new JSONArray();
            if (!ttsReady || tts == null) return arr.toString();
            try {
                Set<Voice> set = tts.getVoices();
                if (set != null) {
                    for (Voice v : set) {
                        Locale loc = v.getLocale();
                        if (loc != null && loc.getLanguage().startsWith("en")) {
                            JSONObject obj = new JSONObject();
                            obj.put("name", v.getName());
                            obj.put("label", v.getName() + " (" + loc.toLanguageTag() + ")");
                            arr.put(obj);
                        }
                    }
                }
            } catch (Exception ignored) {}
            return arr.toString();
        }

        @JavascriptInterface
        public void speak(String text, String voiceName, double rate, double pitch, int gen) {
            if (!ttsReady || tts == null || text == null) return;
            try {
                if (voiceName != null && !voiceName.isEmpty() && !"default".equals(voiceName)) {
                    Set<Voice> set = tts.getVoices();
                    if (set != null) {
                        for (Voice v : set) {
                            if (voiceName.equals(v.getName())) {
                                tts.setVoice(v);
                                break;
                            }
                        }
                    }
                }
                tts.setSpeechRate((float) Math.max(0.4, Math.min(2.5, rate)));
                tts.setPitch((float) Math.max(0.5, Math.min(2.0, pitch)));
                tts.speak(text, TextToSpeech.QUEUE_FLUSH, null, "lume_" + gen);
            } catch (Exception ignored) {}
        }

        @JavascriptInterface
        public void stop() {
            if (tts != null) {
                try { tts.stop(); } catch (Exception ignored) {}
            }
        }
    }
}
