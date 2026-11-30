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
import android.service.notification.StatusBarNotification;
import com.google.android.gms.tasks.Task;
import com.google.firebase.FirebaseApp;
import com.google.firebase.messaging.FirebaseMessaging;
import org.json.JSONObject;
import java.util.Map;

/** Android API adapter only. Message policy and transient enrollment state live in C++. */
public final class GenyPush {
    private static final String PREFS="genycaster_push_v1", CHANNEL="genycaster_activity";
    private static final int ALERT=19040;
    private static final boolean nativeReady=loadNative();
    private GenyPush() {}
    private static boolean loadNative() {
        try {System.loadLibrary("genycaster_push_receiver");return true;}
        catch(LinkageError e){return false;}
    }
    private static boolean uiWakeEnabled=false;
    private static Task<Void> retiringToken;
    private static native void nativeWakeQt(int reason);
    public static synchronized boolean setUiWakeEnabled(boolean enabled){
        uiWakeEnabled=nativeReady&&enabled;return uiWakeEnabled;
    }
    private static void wakeQt(int reason){
        if(uiWakeEnabled)nativeWakeQt(reason);
    }
    private static native long nativeBegin();
    private static native void nativeCancel();
    private static native boolean nativeCurrent(long generation);
    private static native void nativeComplete(long generation,int status,String token,long rotation);
    private static native String nativeTakeToken();
    private static native long nativeBindingRotation(String id);
    private static native int nativeReceive(String version,String kind,String id,String event,String binding,String previous,boolean permitted);
    private static native String nativeTakeProof(String id);
    private static native boolean nativeActivationAllowed(String id,String event,String binding);

    private static SharedPreferences prefs(Context c){return c.getSharedPreferences(PREFS,Context.MODE_PRIVATE);}
    public static boolean available(Context c) {
        try{return nativeReady&&!FirebaseApp.getApps(c).isEmpty();}catch(Exception e){return false;}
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
    public static synchronized String binding(Context c){return nativeReady?prefs(c).getString("subscription",""):"";}
    public static synchronized boolean bind(Context c,String id) {
        if(!nativeReady||!permitted(c))return false;
        long rotation=nativeBindingRotation(id);
        if(rotation<0)return false;
        SharedPreferences p=prefs(c);
        SharedPreferences.Editor edit=p.edit().putString("subscription",id).putLong("bound_version",rotation).remove("rotation");
        if(!id.equals(binding(c)))edit.remove("last_event").remove("activation_id").remove("activation_event");
        boolean saved=edit.commit();
        nativeCancel();
        if(saved)try{FirebaseMessaging.getInstance().setAutoInitEnabled(true);}catch(Exception ignored){}
        return saved;
    }
    public static synchronized void cancelAcquisition(){if(nativeReady)nativeCancel();}
    public static synchronized void clear(Context c) {
        cancelAcquisition();
        prefs(c).edit().clear().commit();
        NotificationManager manager=c.getSystemService(NotificationManager.class);
        if(manager!=null)manager.cancel(ALERT);
        try{FirebaseMessaging.getInstance().setAutoInitEnabled(false);
            if(retiringToken==null||retiringToken.isComplete())retiringToken=FirebaseMessaging.getInstance().deleteToken();}catch(Exception ignored){}
    }
    /** Update an existing alert only; never create a badge-only notification. */
    public static synchronized void setUnreadCount(Context c,int count) {
        if(!nativeReady||binding(c).isEmpty()||!permitted(c)||Build.VERSION.SDK_INT<26)return;
        NotificationManager manager=c.getSystemService(NotificationManager.class);
        if(manager==null)return;
        count=Math.max(0,Math.min(100,count));
        if(count==0){manager.cancel(ALERT);return;}
        for(StatusBarNotification active:manager.getActiveNotifications()){
            if(active.getId()!=ALERT||active.getTag()!=null)continue;
            Notification previous=active.getNotification();
            if(previous.number==count)return;
            manager.notify(ALERT,Notification.Builder.recoverBuilder(c,previous)
                .setNumber(count).setOnlyAlertOnce(true).build());
            return;
        }
    }
    public static synchronized boolean rotationPending(Context c) {
        SharedPreferences p=prefs(c);
        return p.getBoolean("rotation",false)||p.getLong("rotation_version",0)!=p.getLong("bound_version",0);
    }
    static synchronized void tokenChanged(Context c) {
        SharedPreferences p=prefs(c);
        long v=p.getLong("rotation_version",0);
        p.edit().putLong("rotation_version",v==Long.MAX_VALUE?1:v+1).commit();
        if(!binding(c).isEmpty())wakeQt(1);
    }
    public static synchronized boolean acquire(Activity a,boolean requestPermission) {
        if(!available(a))return false;
        final long current=nativeBegin();
        a.runOnUiThread(()->{
            synchronized(GenyPush.class) {
                if(!nativeCurrent(current))return;
                if(requestPermission&&!permitted(a)&&Build.VERSION.SDK_INT>=33) {
                    Intent intent=new Intent(a,GenyPushPermissionActivity.class);
                    intent.putExtra("generation",current);a.startActivity(intent);
                }else finishPermission(a,current,permitted(a));
            }
        });
        return true;
    }
    static synchronized void finishPermission(Context c,long current,boolean granted) {
        if(!nativeReady||!nativeCurrent(current))return;
        if(!granted||!permitted(c)){nativeComplete(current,1,null,0);wakeQt(0);return;}
        channel(c);
        try{
            if(retiringToken!=null){
                if(retiringToken.isComplete()&&!retiringToken.isSuccessful())
                    retiringToken=FirebaseMessaging.getInstance().deleteToken();
                final Task<Void> retirement=retiringToken;
                retiringToken.addOnCompleteListener(task->{
                    synchronized(GenyPush.class){
                        if(retiringToken==retirement&&task.isSuccessful())retiringToken=null;
                        if(!nativeCurrent(current))return;
                        if(task.isSuccessful())finishPermission(c,current,permitted(c));
                        else{nativeComplete(current,2,null,0);wakeQt(0);}
                    }
                });
                return;
            }
            final long rotation=prefs(c).getLong("rotation_version",0);
            FirebaseMessaging.getInstance().getToken().addOnCompleteListener(task->{
                synchronized(GenyPush.class) {
                    if(!nativeCurrent(current))return;
                    nativeComplete(current,task.isSuccessful()?0:2,task.isSuccessful()?task.getResult():null,rotation);
                    wakeQt(0);
                }
            });
        }catch(Exception e){nativeComplete(current,2,null,0);wakeQt(0);}
    }
    public static synchronized String takeToken(){return nativeReady?nativeTakeToken():"";}
    public static synchronized String takeProof(String id){return nativeReady?nativeTakeProof(id):"";}
    static synchronized void receive(Context c,Map<String,String> data) {
        if(!nativeReady)return;
        String id=data.get("subscriptionId"),event=data.get("eventId");
        int disposition=nativeReceive(data.get("version"),data.get("kind"),id,event,binding(c),
            prefs(c).getString("last_event",""),permitted(c));
        if(disposition==1)wakeQt(0);
        if(disposition!=2)return;
        channel(c);
        Intent intent=new Intent(c,GenyPushOpenActivity.class);
        intent.putExtra("subscriptionId",id);
        if(event!=null)intent.putExtra("eventId",event);
        PendingIntent open=PendingIntent.getActivity(c,ALERT,intent,
            PendingIntent.FLAG_UPDATE_CURRENT|PendingIntent.FLAG_IMMUTABLE);
        Notification.Builder notification=Build.VERSION.SDK_INT>=26
            ?new Notification.Builder(c,CHANNEL):new Notification.Builder(c);
        notification.setSmallIcon(R.drawable.geny_push_status)
            .setContentTitle(c.getString(R.string.geny_push_title))
            .setContentText(c.getString(R.string.geny_push_activity))
            .setCategory(Notification.CATEGORY_SOCIAL)
            .setVisibility(Notification.VISIBILITY_PRIVATE).setAutoCancel(true).setContentIntent(open);
        NotificationManager manager=c.getSystemService(NotificationManager.class);
        if(manager!=null){
            manager.notify(ALERT,notification.build());
            if(event!=null&&!event.isEmpty())prefs(c).edit().putString("last_event",event).commit();
        }
    }
    static synchronized boolean rememberActivation(Context c,String id,String event) {
        if(!nativeReady||!nativeActivationAllowed(id,event,binding(c)))return false;
        boolean saved=prefs(c).edit().putString("activation_id",id).putString("activation_event",event==null?"":event).commit();
        if(saved)wakeQt(2);
        return saved;
    }
    public static synchronized String takeActivation(Context c) {
        SharedPreferences p=prefs(c);
        String id=p.getString("activation_id",""),event=p.getString("activation_event","");
        if(!nativeReady||!nativeActivationAllowed(id,event,binding(c)))return "";
        if(!p.edit().remove("activation_id").remove("activation_event").commit())return "";
        try{return new JSONObject().put("subscriptionId",id).put("eventId",event).toString();}
        catch(Exception e){return "";}
    }
}
