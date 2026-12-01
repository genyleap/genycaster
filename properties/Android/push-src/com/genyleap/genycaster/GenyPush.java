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
import android.content.res.Configuration;
import android.content.res.Resources;
import java.util.Locale;
import android.os.Build;
import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.util.Base64;
import android.service.notification.StatusBarNotification;
import com.google.android.gms.tasks.Task;
import com.google.firebase.FirebaseApp;
import com.google.firebase.messaging.FirebaseMessaging;
import org.json.JSONObject;
import java.util.Map;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;
import java.net.URL;
import javax.net.ssl.HttpsURLConnection;
import java.io.InputStream;
import java.io.ByteArrayOutputStream;
import java.nio.charset.StandardCharsets;

/** Android API adapter only. Message policy and transient enrollment state live in C++. */
public final class GenyPush {
    private static final String PREFS="genycaster_push_v1", CHANNEL="genycaster_activity";
    private static final int ALERT=19040, MAX_ALERTS=8;
    private static final String GROUP="genycaster_activity_group", EVENT_TAG="genycaster_event:";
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
    // Locale is a public device preference, independent of subscription
    // credentials. Sign-out must not reset the chosen application language.
    private static SharedPreferences languagePrefs(Context c) {
        return c.getSharedPreferences("genycaster_ui_locale",Context.MODE_PRIVATE);
    }
    private static Context localized(Context c) {
        String language=languagePrefs(c).getString("language","en");
        Locale locale="system".equals(language)
            ?Resources.getSystem().getConfiguration().getLocales().get(0)
            :Locale.forLanguageTag(language);
        Configuration config=new Configuration(c.getResources().getConfiguration());
        config.setLocale(locale);
        return c.createConfigurationContext(config);
    }
    public static synchronized void setLanguage(Context c,String language) {
        if(language==null||!language.matches("system|[a-z]{2,3}"))return;
        SharedPreferences preferences=languagePrefs(c);
        if(!language.equals(preferences.getString("language","en")))
            if(!preferences.edit().putString("language",language).commit())return;
        // A channel's stable ID preserves the user's sound and importance
        // settings; Android permits updating its localized display name.
        channel(c);
    }
    private static String translated(Context c,int resource) {
        return localized(c).getString(resource);
    }
    private static void channel(Context c) {
        if(Build.VERSION.SDK_INT>=26) {
            NotificationManager manager=c.getSystemService(NotificationManager.class);
            if(manager!=null)manager.createNotificationChannel(new NotificationChannel(
                CHANNEL,translated(c,R.string.geny_push_channel),NotificationManager.IMPORTANCE_DEFAULT));
        }
    }
    public static synchronized String binding(Context c){return nativeReady?prefs(c).getString("subscription",""):"";}
    public static synchronized boolean bind(Context c,String id) {
        if(!nativeReady||!permitted(c))return false;
        long rotation=nativeBindingRotation(id);
        if(rotation<0)return false;
        SharedPreferences p=prefs(c);
        SharedPreferences.Editor edit=p.edit().putString("subscription",id).putLong("bound_version",rotation).remove("rotation");
        boolean changed=!id.equals(binding(c));
        if(changed)edit.remove("presentation_capability").remove("presentation_origin").remove("badge_seen").remove("badge_observed").remove("preview_capability").remove("preview_origin").remove("last_event").remove("activation_id").remove("activation_event");
        boolean saved=edit.commit();
        if(saved&&changed)cancelAlerts(c.getSystemService(NotificationManager.class));
        nativeCancel();
        if(saved)try{FirebaseMessaging.getInstance().setAutoInitEnabled(true);}catch(Exception ignored){}
        return saved;
    }
    public static synchronized void cancelAcquisition(){if(nativeReady)nativeCancel();}
    public static synchronized void clear(Context c) {
        cancelAcquisition();
        prefs(c).edit().clear().commit();
        NotificationManager manager=c.getSystemService(NotificationManager.class);
        cancelAlerts(manager);
        try{FirebaseMessaging.getInstance().setAutoInitEnabled(false);
            if(retiringToken==null||retiringToken.isComplete())retiringToken=FirebaseMessaging.getInstance().deleteToken();}catch(Exception ignored){}
    }
    /** Update an existing alert only; never create a badge-only notification. */
    public static synchronized void setUnreadCount(Context c,int count,long seenAt) {
        if(!nativeReady||binding(c).isEmpty())return;
        SharedPreferences p=prefs(c);
        if(seenAt<p.getLong("badge_seen",0))return;
        if(!p.edit().putLong("badge_seen",seenAt).putLong("badge_observed",System.currentTimeMillis()).commit())return;
        updateUnreadCount(c,count);
    }
    private static void updateUnreadCount(Context c,int count) {
        if(!nativeReady||binding(c).isEmpty()||!permitted(c)||Build.VERSION.SDK_INT<26)return;
        NotificationManager manager=c.getSystemService(NotificationManager.class);
        if(manager==null)return;
        count=Math.max(0,Math.min(100,count));
        if(count==0){cancelAlerts(manager);return;}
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
    // The Android manager owns delivered items. Tags identify only validated
    // opaque events, never user content or a caller-provided URL.
    private static boolean eventAlert(StatusBarNotification item) {
        return item.getId()==ALERT&&item.getTag()!=null&&item.getTag().startsWith(EVENT_TAG);
    }
    private static List<StatusBarNotification> eventAlerts(NotificationManager manager) {
        List<StatusBarNotification> items=new ArrayList<>();
        for(StatusBarNotification item:manager.getActiveNotifications())
            if(eventAlert(item))items.add(item);
        items.sort(Comparator.comparingLong(StatusBarNotification::getPostTime));
        return items;
    }
    private static void cancelAlerts(NotificationManager manager) {
        if(manager==null)return;
        for(StatusBarNotification item:eventAlerts(manager))manager.cancel(item.getTag(),ALERT);
        manager.cancel(ALERT);
    }
    private static PendingIntent openIntent(Context c,String id,String event) {
        Intent intent=new Intent(c,GenyPushOpenActivity.class);
        intent.putExtra("subscriptionId",id);
        if(event!=null&&!event.isEmpty()){
            // PendingIntent equality ignores extras; distinct actions prevent
            // a later alert from replacing another alert's activation receipt.
            intent.setAction("com.genyleap.genycaster.PUSH_EVENT."+id+"."+event);
            intent.putExtra("eventId",event);
        }else intent.setAction("com.genyleap.genycaster.PUSH_INBOX."+id);
        return PendingIntent.getActivity(c,ALERT,intent,
            PendingIntent.FLAG_UPDATE_CURRENT|PendingIntent.FLAG_IMMUTABLE);
    }
    private static Notification.Builder alertBuilder(Context c) {
        return new Notification.Builder(c,CHANNEL)
            .setSmallIcon(R.drawable.geny_push_status)
            .setCategory(Notification.CATEGORY_SOCIAL)
            .setVisibility(Notification.VISIBILITY_PRIVATE)
            .setAutoCancel(true);
    }
    private static int activityTitle(String category) {
        if(category==null)return R.string.geny_push_title;
        switch(category) {
            case "reply":return R.string.geny_push_reply;
            case "mention":return R.string.geny_push_mention;
            case "reaction":return R.string.geny_push_reaction;
            case "recast":return R.string.geny_push_recast;
            case "follow":return R.string.geny_push_follow;
            case "quote":return R.string.geny_push_quote;
            case "buzz":return R.string.geny_push_buzz;
            default:return R.string.geny_push_title;
        }
    }
    private static int actorActivityTitle(String category) {
        switch(category) {
            case "reply":return R.string.geny_push_actor_reply;
            case "mention":return R.string.geny_push_actor_mention;
            case "reaction":return R.string.geny_push_actor_reaction;
            case "recast":return R.string.geny_push_actor_recast;
            case "follow":return R.string.geny_push_actor_follow;
            case "quote":return R.string.geny_push_actor_quote;
            case "buzz":return R.string.geny_push_actor_buzz;
            default:return 0;
        }
    }
    private static boolean namedPreview(JSONObject details) {
        if(details==null)return false;
        String actor=details.optString("actor","");
        return !actor.isEmpty()&&actor.length()<=160&&details.optString("text","").length()<=480
            &&actorActivityTitle(details.optString("category"))!=0;
    }
    private static String previewTitle(Context c,JSONObject details) {
        if(namedPreview(details))return translated(c,actorActivityTitle(details.optString("category")))
            .replace("%1",details.optString("actor"));
        return translated(c,activityTitle(details==null?null:details.optString("category")));
    }
    public static synchronized boolean setPresentation(Context c,String id,String capability,String origin) {
        if(!id.equals(binding(c))||!capability.matches("[A-Za-z0-9_-]{43}")||!validOrigin(origin))return false;
        return prefs(c).edit().putString("presentation_capability",capability).putString("presentation_origin",origin).commit();
    }
    private static boolean validOrigin(String origin) {
        try {
            URL url=new URL(origin);
            return "https".equals(url.getProtocol())&&url.getUserInfo()==null&&url.getQuery()==null&&
                url.getRef()==null&&(url.getPath().isEmpty()||"/".equals(url.getPath()))&&
                (url.getPort()==-1||url.getPort()==443);
        }catch(Exception e){return false;}
    }
    private static void applyBackgroundBadge(Context c,JSONObject badge) {
        if(badge==null)return;
        final int count=badge.optInt("count",-1);
        final long observed=badge.optLong("observedAt",-1),seen=badge.optLong("seenAt",-1);
        if(count<0||count>100||seen<0||observed<=0||observed>System.currentTimeMillis()+300000)return;
        SharedPreferences p=prefs(c);
        long lastSeen=p.getLong("badge_seen",0),lastObserved=p.getLong("badge_observed",0);
        if(seen<lastSeen||(seen==lastSeen&&observed<=lastObserved))return;
        if(p.edit().putLong("badge_seen",seen).putLong("badge_observed",observed).commit())updateUnreadCount(c,count);
    }
    public static synchronized boolean previewEnabled(Context c) {
        return nativeReady&&!binding(c).isEmpty()&&!prefs(c).getString("preview_capability","").isEmpty();
    }
    public static synchronized boolean setPreview(Context c,String id,String capability,String origin) {
        SharedPreferences p=prefs(c);
        if(capability.isEmpty()){
            boolean saved=p.edit().remove("preview_capability").remove("preview_origin").commit();
            cancelAlerts(c.getSystemService(NotificationManager.class));
            return saved;
        }
        if(!id.equals(binding(c))||!capability.matches("[A-Za-z0-9_-]{43}"))return false;
        return validOrigin(origin)&&p.edit().putString("preview_capability",capability).putString("preview_origin",origin).commit();
    }
    // Firebase invokes this adapter on a worker thread. The private fetch
    // runs outside the enrollment monitor, then the binding/grant is checked
    // again before any content is displayed.
    private static JSONObject fetchPresentation(String origin,String capability,String id,String event,String preview,boolean combined) {
        HttpsURLConnection connection=null;
        try{
            URL url=new URL(new URL(origin),combined?"/api/v1/cloud/push/presentation/read":"/api/v1/cloud/push/preview/read");
            connection=(HttpsURLConnection)url.openConnection();
            connection.setInstanceFollowRedirects(false);
            connection.setConnectTimeout(2000);connection.setReadTimeout(4000);
            connection.setRequestMethod("POST");connection.setDoOutput(true);
            connection.setRequestProperty("Authorization",(combined?"GenycasterPresentation ":"GenycasterPreview ")+capability);
            connection.setRequestProperty("Content-Type","application/json");
            connection.setRequestProperty("Accept","application/json");
            connection.setUseCaches(false);
            JSONObject body=new JSONObject().put("subscriptionId",id).put("eventId",event);
            if(combined&&!preview.isEmpty())body.put("previewCapability",preview);
            byte[] request=body.toString().getBytes(StandardCharsets.UTF_8);
            connection.setFixedLengthStreamingMode(request.length);
            try(java.io.OutputStream out=connection.getOutputStream()){out.write(request);}
            if(connection.getResponseCode()!=200)return null;
            try(InputStream input=connection.getInputStream();ByteArrayOutputStream output=new ByteArrayOutputStream()){
                byte[] chunk=new byte[512];int n;
                while((n=input.read(chunk))!=-1){if(output.size()+n>40960)return null;output.write(chunk,0,n);}
                return new JSONObject(output.toString("UTF-8"));
            }
        }catch(Exception e){return null;}
        finally{if(connection!=null)connection.disconnect();}
    }
    static void receive(Context c,Map<String,String> data) {
        String id=data.get("subscriptionId"),event=data.get("eventId");
        String capability,origin,presentation,presentationOrigin;
        synchronized(GenyPush.class){
            if(!nativeReady)return;
            int disposition=nativeReceive(data.get("version"),data.get("kind"),id,event,binding(c),
                prefs(c).getString("last_event",""),permitted(c));
            if(disposition==1)wakeQt(0);
            if(disposition!=2)return;
            capability=prefs(c).getString("preview_capability","");
            origin=prefs(c).getString("preview_origin","");
            presentation=prefs(c).getString("presentation_capability","");
            presentationOrigin=prefs(c).getString("presentation_origin","");
        }
        JSONObject details=null,badge=null;
        if(event!=null&&!event.isEmpty()){
            if(!presentation.isEmpty()){
                JSONObject result=fetchPresentation(presentationOrigin,presentation,id,event,capability,true);
                if(result!=null){details=result.optJSONObject("preview");badge=result.optJSONObject("badge");}
            }else if(!capability.isEmpty())details=fetchPresentation(origin,capability,id,event,"",false);
        }
        synchronized(GenyPush.class){
            if(!nativeActivationAllowed(id,event,binding(c))||!permitted(c))return;
            if(!capability.equals(prefs(c).getString("preview_capability","")))details=null;
            showAlert(c,id,event,details);
            if(presentation.equals(prefs(c).getString("presentation_capability","")))applyBackgroundBadge(c,badge);
        }
    }
    private static void showAlert(Context c,String id,String event,JSONObject details) {
        NotificationManager manager=c.getSystemService(NotificationManager.class);
        if(manager==null)return;
        channel(c);
        Notification publicAlert=alertBuilder(c)
            .setContentTitle(translated(c,R.string.geny_push_title))
            .setContentText(translated(c,R.string.geny_push_activity)).build();
        if(event==null||event.isEmpty()){
            // Version 1 has no event identity; retain the generic inbox wake.
            manager.notify(ALERT,alertBuilder(c)
                .setContentTitle(translated(c,R.string.geny_push_title))
                .setContentText(translated(c,R.string.geny_push_activity))
                .setPublicVersion(publicAlert).setContentIntent(openIntent(c,id,null)).build());
            return;
        }
        String tag=EVENT_TAG+event;
        List<StatusBarNotification> active=eventAlerts(manager);
        for(StatusBarNotification item:active)if(tag.equals(item.getTag()))return;
        // Bound the OS queue even when the app is never opened.
        for(int i=0;i<=active.size()-MAX_ALERTS;i++)manager.cancel(active.get(i).getTag(),ALERT);
        Notification.Builder child=alertBuilder(c)
            .setContentTitle(previewTitle(c,details))
            .setContentText(previewBody(c,details))
            .setStyle(new Notification.BigTextStyle().bigText(previewBody(c,details)))
            .setPublicVersion(publicAlert).setContentIntent(openIntent(c,id,event))
            .setGroup(GROUP).setGroupAlertBehavior(Notification.GROUP_ALERT_CHILDREN)
            .setOnlyAlertOnce(true);
        Bitmap avatar=previewAvatar(details);
        if(avatar!=null)child.setLargeIcon(avatar);
        Notification summary=alertBuilder(c)
            .setContentTitle(translated(c,R.string.geny_push_title))
            .setContentText(translated(c,R.string.geny_push_activity))
            .setPublicVersion(publicAlert).setContentIntent(openIntent(c,id,null))
            .setGroup(GROUP).setGroupSummary(true)
            .setGroupAlertBehavior(Notification.GROUP_ALERT_CHILDREN)
            .setOnlyAlertOnce(true).build();
        manager.notify(ALERT,summary);
        manager.notify(tag,ALERT,child.build());
        prefs(c).edit().putString("last_event",event).commit();
    }
    private static Bitmap previewAvatar(JSONObject details) {
        if(details==null)return null;
        JSONObject avatar=details.optJSONObject("avatar");
        if(avatar==null)return null;
        String mime=avatar.optString("mime"),data=avatar.optString("data");
        if(!("image/png".equals(mime)||"image/jpeg".equals(mime))||data.length()>32768)return null;
        try{
            byte[] bytes=Base64.decode(data,Base64.DEFAULT);
            if(bytes.length>24576)return null;
            BitmapFactory.Options options=new BitmapFactory.Options();options.inJustDecodeBounds=true;
            BitmapFactory.decodeByteArray(bytes,0,bytes.length,options);
            if(options.outWidth<1||options.outHeight<1||options.outWidth>256||options.outHeight>256||
                !mime.equals(options.outMimeType))return null;
            options.inJustDecodeBounds=false;
            return BitmapFactory.decodeByteArray(bytes,0,bytes.length,options);
        }catch(Exception e){return null;}
    }
    private static String previewBody(Context c,JSONObject details) {
        if(details==null)return translated(c,R.string.geny_push_activity);
        String actor=details.optString("actor",""),text=details.optString("text","");
        if(actor.length()>160||text.length()>480)return translated(c,R.string.geny_push_activity);
        if(namedPreview(details))return text;
        if(actor.isEmpty())return text.isEmpty()?translated(c,R.string.geny_push_activity):text;
        return text.isEmpty()?actor:actor+" — "+text;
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
