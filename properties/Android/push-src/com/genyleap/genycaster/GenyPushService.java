package com.genyleap.genycaster;
import com.google.firebase.messaging.FirebaseMessagingService;
import com.google.firebase.messaging.RemoteMessage;
public final class GenyPushService extends FirebaseMessagingService {
    @Override public void onMessageReceived(RemoteMessage message) {GenyPush.receive(this,message.getData());}
    @Override public void onNewToken(String token) {GenyPush.tokenChanged(this);}
}
