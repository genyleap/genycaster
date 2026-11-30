package com.genyleap.genycaster;
import android.Manifest;
import android.app.Activity;
import android.os.Bundle;
import android.content.pm.PackageManager;
import android.os.Build;
public final class GenyPushPermissionActivity extends Activity {
    private long generation;
    @Override public void onCreate(Bundle saved) {
        super.onCreate(saved);generation=getIntent().getLongExtra("generation",-1L);
        if(Build.VERSION.SDK_INT>=33 && !GenyPush.permitted(this))
            requestPermissions(new String[]{Manifest.permission.POST_NOTIFICATIONS},19040);
        else {GenyPush.finishPermission(this,generation,GenyPush.permitted(this));finish();}
    }
    @Override public void onRequestPermissionsResult(int request,String[] permissions,int[] results) {
        super.onRequestPermissionsResult(request,permissions,results);
        if(request==19040) {
            GenyPush.finishPermission(this,generation,results.length==1&&results[0]==PackageManager.PERMISSION_GRANTED);
            finish();
        }
    }
}
