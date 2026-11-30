package com.genyleap.genycaster;
import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
public final class GenyPushOpenActivity extends Activity {
    @Override public void onCreate(Bundle saved) {
        super.onCreate(saved);
        if(GenyPush.rememberActivation(this,getIntent().getStringExtra("subscriptionId"),getIntent().getStringExtra("eventId"))) {
            Intent launch=getPackageManager().getLaunchIntentForPackage(getPackageName());
            if(launch!=null){launch.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK|Intent.FLAG_ACTIVITY_CLEAR_TOP|Intent.FLAG_ACTIVITY_SINGLE_TOP);startActivity(launch);}
        }
        finish();
    }
}
