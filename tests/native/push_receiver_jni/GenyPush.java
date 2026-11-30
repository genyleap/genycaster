package com.genyleap.genycaster;

// Host JVM integration test. These signatures must match the actual Android
// adapter. It loads the same headless C++ source without Qt or Firebase.
public final class GenyPush {
    private static native long nativeBegin();
    private static native void nativeCancel();
    private static native boolean nativeCurrent(long generation);
    private static native void nativeComplete(long generation,int status,String token,long rotation);
    private static native String nativeTakeToken();
    private static native long nativeBindingRotation(String id);
    private static native int nativeReceive(String version,String kind,String id,String event,String binding,String previous,boolean permitted);
    private static native String nativeTakeProof(String id);
    private static native boolean nativeActivationAllowed(String id,String event,String binding);

    private static final String ID="11111111-2222-4333-8444-555555555555";
    private static final String OTHER="22222222-3333-4444-8555-666666666666";
    private static final String TOKEN="test-fcm-token:0123456789";
    private static final String SECRET="A".repeat(43);
    private static void require(boolean value,String why){
        if(!value)throw new AssertionError(why);
    }
    public static void main(String[] args){
        System.loadLibrary("genycaster_push_receiver");
        require(nativeReceive("2","inbox-wake",ID,"social:1",ID,"",true)==2,"cold receiver");
        require(nativeReceive("2","inbox-wake",ID,"social:1",ID,"social:1",true)==0,"dedupe");
        require(nativeReceive("2","inbox-wake",ID,"social:1",OTHER,"",true)==0,"wrong binding");
        require(nativeReceive("2","inbox-wake",ID,"social:1",ID,"",false)==0,"no permission");
        require(nativeReceive("1","inbox-wake",ID,null,ID,null,true)==2,"legacy receipt");
        require(nativeReceive("1","inbox-wake",ID,"x".repeat(193),ID,null,true)==0,"oversized receipt");
        require(nativeReceive("2","inbox-wake",ID,"prove:"+SECRET,ID,"",true)==0,"cold challenge denied");
        long old=nativeBegin(),current=nativeBegin();
        require(!nativeCurrent(old)&&nativeCurrent(current),"generation isolation");
        nativeComplete(old,0,TOKEN,2);
        require(nativeTakeToken().isEmpty(),"old token callback rejected");
        nativeComplete(current,0,TOKEN,3);
        require(nativeTakeToken().contains(TOKEN),"token callback");
        require(nativeTakeToken().isEmpty(),"token consumed");
        require(nativeBindingRotation(ID)==3,"rotation epoch");
        require(nativeReceive("2","inbox-wake",OTHER,"prove:"+SECRET,"","",true)==1,"proof");
        require(nativeTakeProof(ID).isEmpty(),"wrong proof id");
        require(nativeTakeProof(OTHER).equals(SECRET),"proof transfer");
        require(nativeTakeProof(OTHER).isEmpty(),"one-time transfer");
        require(!nativeActivationAllowed(ID,"prove:"+SECRET,ID),"proof not activation");
        require(!nativeActivationAllowed(ID,"social:1",OTHER),"wrong activation binding");
        require(nativeActivationAllowed(ID,null,ID),"inbox activation");
        nativeCancel();
        require(nativeBindingRotation(ID)==-1,"cancel bind");
        require(!nativeCurrent(current),"cancel callback");
        System.out.println("Host JVM/JNI receiver integration passed");
    }
}
