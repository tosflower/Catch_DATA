package com.xiaocheng.dual;

import android.Manifest;
import android.annotation.SuppressLint;
import android.app.Activity;
import android.content.Context;
import android.content.pm.PackageManager;
import android.graphics.Typeface;
import android.hardware.*;
import android.location.*;
import android.os.*;
import android.text.InputType;
import android.view.View;
import android.view.WindowManager;
import android.webkit.*;
import android.widget.*;
import java.io.IOException;
import java.util.regex.*;
import org.json.JSONObject;

public final class MainActivity extends Activity implements SensorEventListener,LocationListener {
    private WebView panel;
    private boolean sensor, unified;
    private String role, address="";
    private static final String[] MODES={"combined","sensor","command"};
    private static final String[] LABELS={"单机一体","车载传感器","手持指挥"};
    private final String[] links={"","",""};
    private int mode;
    private SensorManager sensors;
    private LocationManager gps;
    private Location fix;
    private long sampleNanos;
    private double magnetic, uncertainty;
    private int quality;
    private static final Pattern LINK=Pattern.compile(
        "http://((?:[0-9]{1,3}\\.){3}[0-9]{1,3}):([0-9]{1,5})/(sensor|command|combined)#([a-zA-Z0-9_-]{12})");

    @Override public void onCreate(Bundle state) {
        super.onCreate(state);
        unified=getPackageName().endsWith(".unified");
        mode=unified?0:getPackageName().endsWith(".sensor")?1:2;
        sensors=getSystemService(SensorManager.class);
        gps=getSystemService(LocationManager.class);
        getWindow().setStatusBarColor(0xfff4f2ee);
        getWindow().getDecorView().setSystemUiVisibility(View.SYSTEM_UI_FLAG_LIGHT_STATUS_BAR);
        home();
    }

    private int dp(int v){return Math.round(getResources().getDisplayMetrics().density*v);}
    private void label(LinearLayout box,String s,int size,int color){
        TextView text=new TextView(this);
        text.setText(s);text.setTextSize(size);text.setTextColor(color);
        if(size>22)text.setTypeface(Typeface.DEFAULT_BOLD);
        text.setPadding(0,dp(9),0,dp(9));
        box.addView(text);
    }

    private void home(){
        role=MODES[mode];
        sensor=mode!=2;
        address=links[mode];
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        ScrollView page=new ScrollView(this);
        page.setBackgroundColor(0xfff4f2ee);
        LinearLayout box=new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(18),dp(30),dp(18),dp(24));
        page.addView(box);
        ImageView logo=new ImageView(this);
        logo.setImageDrawable(getApplicationInfo().loadIcon(getPackageManager()));
        box.addView(logo,dp(64),dp(64));
        int accent=mode==1?0xff087c62:0xff2f6bea;
        label(box,"星途   /   JETSON",14,accent);
        label(box,unified?"星途车控":LABELS[mode],28,0xff151b25);
        if(unified){
            LinearLayout tabs=new LinearLayout(this);
            box.addView(tabs,-1,-2);
            for(int i=0;i<MODES.length;i++){
                final int n=i;
                Button tab=new Button(this);
                tab.setText(LABELS[i]);tab.setTextSize(13);tab.setPadding(0,0,0,0);
                tab.setBackgroundTintList(android.content.res.ColorStateList.valueOf(i==mode?accent:0xffe4e7ee));
                tab.setTextColor(i==mode?0xffffffff:0xff384458);
                tab.setOnClickListener(v->{if(mode!=n){mode=n;home();}});
                tabs.addView(tab,new LinearLayout.LayoutParams(0,dp(54),1));
            }
        }
        label(box,mode==0?"同一部手机采集定位、指南针并控制小车。请把手机水平固定在车上，顶部朝车头，停车后再操作。":
            sensor?"手机水平固定，屏幕朝上，顶部指向车头。开启精确定位，保持页面在前台。":"使用车载手机的定位和航向，查看视频、选择目的地和控制小车。",16,0xff505768);
        label(box,"粘贴 Jetson 的 /"+role+" 完整链接",14,accent);
        EditText url=new EditText(this);
        url.setInputType(InputType.TYPE_CLASS_TEXT|InputType.TYPE_TEXT_VARIATION_URI|InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS);
        url.setSingleLine(true);
        url.setHint("http://10.42.0.1:8765/"+role+"#…");
        url.setText(address);url.setSelectAllOnFocus(true);url.setTextSize(15);
        box.addView(url,-1,dp(58));
        Button go=new Button(this);
        go.setText(mode==0?"连接并开启一体控制":sensor?"连接并上传传感器数据":"连接指挥台");
        go.setBackgroundTintList(android.content.res.ColorStateList.valueOf(accent));
        go.setTextColor(0xffffffff);
        box.addView(go,-1,dp(62));
        label(box,"仅在可信局域网内使用。退到后台会断开连接。",13,0xff505768);
        go.setOnClickListener(v->{
            String s=url.getText().toString().trim();
            Matcher m=LINK.matcher(s);
            if(!m.matches()||!role.equals(m.group(3))||!valid(m.group(1),Integer.parseInt(m.group(2)))){
                url.setError("请使用本角色的局域网完整链接，包含 # 后的连接码");return;
            }
            address=s;links[mode]=s;
            if(sensor && checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION)!=PackageManager.PERMISSION_GRANTED){
                requestPermissions(new String[]{Manifest.permission.ACCESS_COARSE_LOCATION,Manifest.permission.ACCESS_FINE_LOCATION},10);
                return;
            }
            open();
        });
        setContentView(page);
    }

    private boolean valid(String ip,int port){
        if(port==0||port>65535)return false;
        String[] p=ip.split("\\.");
        for(String v:p)if(Integer.parseInt(v)>255||(v.startsWith("0")&&v.length()>1))return false;
        int a=Integer.parseInt(p[0]),b=Integer.parseInt(p[1]);
        return a==10||(a==192&&b==168)||(a==172&&b>=16&&b<=31)||(a==100&&b>=64&&b<=127);
    }

    @Override public void onRequestPermissionsResult(int request,String[] names,int[] results){
        super.onRequestPermissionsResult(request,names,results);
        if(request!=10)return;
        if(checkSelfPermission(Manifest.permission.ACCESS_FINE_LOCATION)==PackageManager.PERMISSION_GRANTED)open();
        else Toast.makeText(this,"需要精确定位权限才能上传导航数据",Toast.LENGTH_LONG).show();
    }

    @SuppressLint({"SetJavaScriptEnabled","MissingPermission"})
    private void open(){
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        panel=new WebView(this);
        WebSettings s=panel.getSettings();
        s.setAllowFileAccess(false);s.setAllowContentAccess(false);
        final boolean sensorOnly=mode==1;
        s.setJavaScriptEnabled(true);s.setDomStorageEnabled(!sensorOnly);s.setCacheMode(WebSettings.LOAD_NO_CACHE);
        if(sensor){
            fix=null;sampleNanos=0;quality=0;
            Sensor rotation=sensors.getDefaultSensor(Sensor.TYPE_ROTATION_VECTOR);
            if(rotation!=null)sensors.registerListener(this,rotation,50000);
            if(gps.getAllProviders().contains(LocationManager.GPS_PROVIDER))
                gps.requestLocationUpdates(LocationManager.GPS_PROVIDER,500,0f,this);
            // Deliver samples only to the top document, never to a map iframe.
            final WebView active=panel;
            final Readings readings=new Readings();
            active.postDelayed(new Runnable(){
                @Override public void run(){
                    if(panel!=active)return;
                    active.evaluateJavascript("if(window.onHandset)window.onHandset("+readings.read()+")",null);
                    active.postDelayed(this,80);
                }
            },100);
        }
        panel.setWebViewClient(new WebViewClient(){
            @Override public boolean shouldOverrideUrlLoading(WebView view,WebResourceRequest r){
                return r.isForMainFrame()||sensorOnly;
            }
            @Override public WebResourceResponse shouldInterceptRequest(WebView view,WebResourceRequest r){
                if(r.isForMainFrame()){
                    try{return new WebResourceResponse("text/html","UTF-8",getAssets().open("station.html"));}
                    catch(IOException ignored){}
                }else if(!sensorOnly)return null;
                return new WebResourceResponse("text/plain","UTF-8",null);
            }
        });
        setContentView(panel);
        panel.loadUrl(address);
    }

    @Override public synchronized void onLocationChanged(Location l){
        if(!l.isFromMockProvider())fix=new Location(l);
    }
    @Override public void onProviderEnabled(String p){}
    @Override public synchronized void onProviderDisabled(String p){fix=null;}
    @Override public void onStatusChanged(String p,int s,Bundle b){}
    @Override public void onAccuracyChanged(Sensor s,int a){}
    @Override public synchronized void onSensorChanged(SensorEvent e){
        float[] r=new float[9],angles=new float[3];
        SensorManager.getRotationMatrixFromVector(r,e.values);
        SensorManager.getOrientation(r,angles);
        magnetic=Math.toDegrees(angles[0]);
        quality=e.accuracy;
        uncertainty=e.values.length>4?Math.toDegrees(e.values[4]):-1;
        if(Math.abs(angles[1])>.52||Math.abs(angles[2])>.52)quality=0;
        sampleNanos=e.timestamp;
    }

    private final class Readings {
        public String read(){
            synchronized(MainActivity.this){
                try{
                    JSONObject d=new JSONObject();
                    long now=SystemClock.elapsedRealtimeNanos();
                    int battery=getSystemService(BatteryManager.class).getIntProperty(BatteryManager.BATTERY_PROPERTY_CAPACITY);
                    if(battery>=0 && battery<=100)d.put("battery",battery);
                    d.put("quality",quality);
                    if(fix!=null && fix.hasAccuracy() && fix.getAccuracy()>0){
                        d.put("pos",new org.json.JSONArray().put(fix.getLongitude()).put(fix.getLatitude()));
                        d.put("accuracy",fix.getAccuracy());
                        d.put("fixAge",Math.max(0,(now-fix.getElapsedRealtimeNanos())/1e9));
                        if(sampleNanos>0 && quality>=SensorManager.SENSOR_STATUS_ACCURACY_MEDIUM && uncertainty<=30){
                            GeomagneticField field=new GeomagneticField((float)fix.getLatitude(),(float)fix.getLongitude(),
                                (float)fix.getAltitude(),System.currentTimeMillis());
                            d.put("heading",(magnetic+field.getDeclination()+360)%360);
                            d.put("headingAge",Math.max(0,(now-sampleNanos)/1e9));
                            d.put("trueNorth",true);
                        }
                    }
                    return d.toString();
                }catch(Exception ex){return "{}";}
            }
        }
    }

    private void close(){
        if(panel==null)return;
        if(sensor){
            sensors.unregisterListener(this);gps.removeUpdates(this);
        }
        WebView old=panel;panel=null;
        old.evaluateJavascript("window.shutdown?.()",null);
        home();old.destroy();
    }
    @Override protected void onPause(){close();super.onPause();}
    @Override public void onBackPressed(){if(panel!=null)close();else super.onBackPressed();}
}
