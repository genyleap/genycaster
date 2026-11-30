package com.genyleap.genycaster;

import android.Manifest;
import android.app.Activity;
import android.app.Notification;
import android.app.NotificationChannel;
import android.app.NotificationManager;
import android.app.PendingIntent;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.PackageManager;
import android.os.Build;
import com.google.firebase.FirebaseApp;
import com.google.firebase.messaging.FirebaseMessaging;
import org.json.JSONObject;
import java.util.Map;
import java.util.LinkedHashMap;
import android.os.SystemClock;

/** Native, opt-in notification state. No Qt runtime or account credentials. */
public final class GenyPush {
    private static final String PREFS="genycaster_push_v1";
    private static final String CHANNEL="genycaster_activity";
    private static final int ALERT=19040;
    private static int generation=0;
    private static String result="";
    private static long proofUntil=0;
    private static final Map<String,String> proofs=new LinkedHashMap<>();
    public static synchronized String takeProof(String id) {
        if(SystemClock.elapsedRealtime()>proofUntil){proofs.clear();return "";}
        String secret=proofs.remove(id);
        return secret==null?"":secret;
    }
    private GenyPush() {}
    static SharedPreferences prefs(Context c) {return c.getSharedPreferences(PREFS,Context.MODE_PRIVATE);}
    static boolean uuid(String id){return id!=null&&id.matches("[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}");}
    static boolean eventId(String id){return id!=null&&id.matches("[A-Za-z0-9:_-]{1,192}");}
    public static boolean available(Context c) {
        try{return !FirebaseApp.getApps(c).isEmpty();}catch(Exception e){return false;}
    }
    public static boolean permitted(Context c) {
        NotificationManager manager=c.getSystemService(NotificationManager.class);
        return manager!=null&&manager.areNotificationsEnabled()
            &&(Build.VERSION.SDK_INT<33||c.checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS)==PackageManager.PERMISSION_GRANTED);
    }
    private static void channel(Context c) {
        if(Build.VERSION.SDK_INT>=26) {
            NotificationManager manager=c.getSystemService(NotificationManager.class);
            if(manager!=null)manager.createNotificationChannel(new NotificationChannel(
                CHANNEL,c.getString(R.string.geny_push_channel),NotificationManager.IMPORTANCE_DEFAULT));
        }
    }
    public static synchronized String binding(Context c) {return prefs(c).getString("subscription","");}
    public static synchronized boolean bind(Context c,String id) {
        if(!uuid(id)||!permitted(c))return false;
        boolean saved=prefs(c).edit().putString("subscription",id).putBoolean("rotation",false).commit();
        if(saved){proofUntil=0;proofs.clear();}
        if(saved)try{FirebaseMessaging.getInstance().setAutoInitEnabled(true);}catch(Exception ignored){}
        return saved;
    }
    public static synchronized void clear(Context c) {
        generation++;result="";proofUntil=0;proofs.clear();
        prefs(c).edit().clear().commit();
        NotificationManager manager=c.getSystemService(NotificationManager.class);
        if(manager!=null)manager.cancel(ALERT);
        try{FirebaseMessaging.getInstance().setAutoInitEnabled(false);
            FirebaseMessaging.getInstance().deleteToken();}catch(Exception ignored){}
    }
    public static synchronized boolean rotationPending(Context c) {
        return prefs(c).getBoolean("rotation",false);
    }
    static synchronized void tokenChanged(Context c) {
        if(uuid(binding(c)))prefs(c).edit().putBoolean("rotation",true).commit();
    }
    public static synchronized boolean acquire(Activity a,boolean requestPermission) {
        if(!available(a))return false;
        final int current=++generation;result="";proofs.clear();proofUntil=0;
        a.runOnUiThread(()->{
            if(requestPermission&&!permitted(a)&&Build.VERSION.SDK_INT>=33) {
                Intent intent=new Intent(a,GenyPushPermissionActivity.class);
                intent.putExtra("generation",current);a.startActivity(intent);
            }else finishPermission(a,current,permitted(a));
        });
        return true;
    }
    static synchronized void finishPermission(Context c,int current,boolean granted) {
        if(current!=generation)return;
        if(!granted||!permitted(c)){result="{\"permission\":\"denied\"}";return;}
        channel(c);
        try{
            FirebaseMessaging messaging=FirebaseMessaging.getInstance();
            messaging.getToken().addOnCompleteListener(task->{
                synchronized(GenyPush.class) {
                    if(current!=generation)return;
                    if(!task.isSuccessful()||task.getResult()==null){result="{\"error\":\"registration_failed\"}";return;}
                    try{proofUntil=SystemClock.elapsedRealtime()+90000;result=new JSONObject().put("endpoint",task.getResult()).put("permission","granted").toString();}
                    catch(Exception e){result="{\"error\":\"registration_failed\"}";}
                }
            });
        }catch(Exception e){result="{\"error\":\"registration_failed\"}";}
    }
    public static synchronized String takeToken() {String value=result;result="";return value;}
    static synchronized void receive(Context c,Map<String,String> data) {
        String id=data.get("subscriptionId"),event=data.get("eventId"),version=data.get("version");
        if("inbox-wake".equals(data.get("kind"))&&"2".equals(version)&&uuid(id)&&event!=null&&event.startsWith("prove:")){
            if(SystemClock.elapsedRealtime()<=proofUntil&&permitted(c)&&event.substring(6).matches("[A-Za-z0-9_-]{43}")){
                if(proofs.size()>=8)proofs.remove(proofs.keySet().iterator().next());
                proofs.put(id,event.substring(6));
            }
            return;
        }
        if(!"inbox-wake".equals(data.get("kind"))||!uuid(id)||!id.equals(binding(c))
            ||!permitted(c)||(!"1".equals(version)&&!("2".equals(version)&&eventId(event))))return;
        channel(c);
        Intent intent=new Intent(c,GenyPushOpenActivity.class);
        intent.putExtra("subscriptionId",id);
        if("2".equals(version))intent.putExtra("eventId",event);
        PendingIntent open=PendingIntent.getActivity(c,ALERT,intent,
            PendingIntent.FLAG_UPDATE_CURRENT|PendingIntent.FLAG_IMMUTABLE);
        Notification.Builder notification=Build.VERSION.SDK_INT>=26
            ?new Notification.Builder(c,CHANNEL):new Notification.Builder(c);
        notification.setSmallIcon(R.drawable.geny_push_status)
            .setContentTitle("Genycaster").setContentText(c.getString(R.string.geny_push_activity))
            .setVisibility(Notification.VISIBILITY_PRIVATE).setAutoCancel(true).setContentIntent(open);
        NotificationManager manager=c.getSystemService(NotificationManager.class);
        if(manager!=null)manager.notify(ALERT,notification.build());
    }
    static synchronized boolean rememberActivation(Context c,String id,String event) {
        if(!uuid(id)||!id.equals(binding(c))||(event!=null&&!eventId(event)))return false;
        return prefs(c).edit().putString("activation_id",id).putString("activation_event",event==null?"":event).commit();
    }
    public static synchronized String takeActivation(Context c) {
        SharedPreferences p=prefs(c);
        String id=p.getString("activation_id",""),event=p.getString("activation_event","");
        if(!uuid(id)||!id.equals(binding(c)))return "";
        p.edit().remove("activation_id").remove("activation_event").commit();
        try{return new JSONObject().put("subscriptionId",id).put("eventId",event).toString();}
        catch(Exception e){return "";}
    }
}
