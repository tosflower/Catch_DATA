package com.xiaocheng.roscar;

import android.app.Activity;
import android.os.Bundle;
import android.graphics.Typeface;
import android.text.InputType;
import android.view.View;
import android.view.WindowManager;
import android.view.inputmethod.InputMethodManager;
import android.webkit.*;
import android.widget.*;
import java.io.IOException;
import java.util.regex.*;

public final class MainActivity extends Activity {
    private WebView panel;
    private String lastAddress = "";
    private static final int PAPER = 0xfff4f2ee, BLUE = 0xff2f6bea;
    private static final Pattern LINK = Pattern.compile(
        "http://((?:[0-9]{1,3}\\.){3}[0-9]{1,3}):([0-9]{1,5})/#([A-Za-z0-9_-]{12})");

    @Override public void onCreate(Bundle b) {
        super.onCreate(b);
        getWindow().setStatusBarColor(PAPER);
        getWindow().setNavigationBarColor(PAPER);
        getWindow().getDecorView().setSystemUiVisibility(
            View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR | View.SYSTEM_UI_FLAG_LIGHT_NAVIGATION_BAR);
        home();
    }

    private int dp(int n) { return Math.round(n * getResources().getDisplayMetrics().density); }

    private void label(LinearLayout box, String s, int size, int color) {
        TextView v = new TextView(this);
        v.setText(s);
        v.setTextColor(color);
        v.setTextSize(size);
        v.setPadding(0, dp(8), 0, dp(12));
        if (size >= 22) v.setTypeface(Typeface.DEFAULT_BOLD);
        box.addView(v);
    }

    private void home() {
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        ScrollView page = new ScrollView(this);
        page.setBackgroundColor(PAPER);
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(24),dp(48),dp(24),dp(24));
        page.addView(box);
        ImageView icon = new ImageView(this);
        icon.setImageDrawable(getApplicationInfo().loadIcon(getPackageManager()));
        box.addView(icon,dp(62),dp(62));
        label(box,"星途   /   ROS 2",14,BLUE);
        label(box,"连接小车",30,0xff16171b);
        label(box,"手机与上位机连接同一 Wi-Fi，粘贴控制台显示的完整链接，包括 # 后的连接码。",16,0xff53565e);
        EditText url = new EditText(this);
        url.setSingleLine(true);
        url.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI
                         | InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        url.setHint("http://192.168.1.20:8080/#…");
        url.setText(lastAddress);
        url.setSelectAllOnFocus(true);
        url.setTextSize(16);
        box.addView(url,-1,dp(64));
        Button connect = new Button(this);
        connect.setText("打开控制台");
        connect.setTextSize(17);
        connect.setBackgroundTintList(android.content.res.ColorStateList.valueOf(BLUE));
        connect.setTextColor(0xffffffff);
        box.addView(connect,-1,dp(64));
        label(box,"在上位机的 phone 目录运行",14,0xff53565e);
        label(box,"模拟测试    python3 server.py --demo\n实车控制    python3 server.py",15,0xff16171b);
        label(box,"仅在可信局域网使用。切到后台会断开控制，返回后需重新连接。",13,0xff53565e);
        connect.setOnClickListener(v -> {
            String input = url.getText().toString().trim();
            Matcher m = LINK.matcher(input);
            if (!m.matches() || !valid(m.group(1), Integer.parseInt(m.group(2)))) {
                url.setError("请使用完整的局域网 IPv4 链接，包含端口与 12 位连接码");
                return;
            }
            getSystemService(InputMethodManager.class).hideSoftInputFromWindow(url.getWindowToken(),0);
            lastAddress = input;
            open(input);
        });
        setContentView(page);
    }

    private static boolean valid(String ip, int port) {
        if (port < 1 || port > 65535) return false;
        String[] parts = ip.split("\\.");
        for (String s : parts)
            if (Integer.parseInt(s) > 255 || (s.length()>1 && s.startsWith("0"))) return false;
        int a = Integer.parseInt(parts[0]), b = Integer.parseInt(parts[1]);
        return a==10 || (a==192 && b==168) || (a==172 && b>=16 && b<=31)
            || (a==100 && b>=64 && b<=127) || (a==169 && b==254);
    }

    private void open(String url) {
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        panel = new WebView(this);
        WebSettings settings = panel.getSettings();
        settings.setAllowFileAccess(false);
        settings.setAllowContentAccess(false);
        settings.setJavaScriptEnabled(true);
        settings.setCacheMode(WebSettings.LOAD_NO_CACHE);
        // Serve the packaged UI under the selected server origin for WebSocket authentication.
        panel.setWebViewClient(new WebViewClient() {
            @Override public boolean shouldOverrideUrlLoading(WebView v, WebResourceRequest r) {
                return true;
            }
            @Override public WebResourceResponse shouldInterceptRequest(WebView v, WebResourceRequest r) {
                if (r.isForMainFrame()) {
                    try {
                        return new WebResourceResponse("text/html","UTF-8",getAssets().open("index.html"));
                    } catch (IOException ignored) { }
                }
                return new WebResourceResponse("text/plain","UTF-8",null);
            }
        });
        setContentView(panel);
        panel.loadUrl(url);
    }

    private void disconnect() {
        if (panel==null) return;
        WebView old = panel;
        panel = null;
        old.evaluateJavascript("if(typeof stop==='function')stop();if(typeof ws!=='undefined')ws.close()",null);
        home();
        old.destroy();
    }

    @Override public void onBackPressed() {
        if (panel!=null) disconnect();
        else super.onBackPressed();
    }

    @Override protected void onPause() {
        disconnect();
        super.onPause();
    }
}
