package org.a840forge.lab;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Context;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.res.AssetManager;
import android.graphics.Typeface;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.PowerManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.BufferedInputStream;
import java.io.BufferedOutputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.util.Locale;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;

import org.json.JSONObject;

public final class MainActivity extends Activity {
    private static final int REQUEST_IMPORT_TURNIP = 840;
    private static final long MAX_DRIVER_BYTES = 128L * 1024L * 1024L;
    private static final String DRIVER_LIBRARY = "libvulkan_freedreno.so";
    private static final String PREFS = "a840_driver_selection";
    static { System.loadLibrary("a840lab"); }

    private native String nativeRun(AssetManager assets,String reportPath,int thermalStatus,
        String nativeLibraryDir,String customDriverDir,boolean useTurnip,String driverSha256);

    private ExecutorService worker;
    private TextView output,driverStatus;
    private Button runButton;
    private String lastReport="";
    private File reportFile,driverRoot,activeDriverDir,activeDriverLibrary;
    private SharedPreferences preferences;

    @Override protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        worker=Executors.newSingleThreadExecutor();
        preferences=getSharedPreferences(PREFS,MODE_PRIVATE);
        File baseDir=getExternalFilesDir(null);
        reportFile=new File(baseDir!=null?baseDir:getFilesDir(),"a840-forge-report.json");
        driverRoot=new File(getFilesDir(),"gpu-drivers");
        activeDriverDir=new File(driverRoot,"active");
        activeDriverLibrary=new File(activeDriverDir,DRIVER_LIBRARY);

        LinearLayout root=new LinearLayout(this);root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(18),dp(18),dp(18),dp(18));
        TextView title=new TextView(this);title.setText("A840 FORGE — Vulkan Shader Lab");
        title.setTextSize(21);title.setTypeface(Typeface.DEFAULT,Typeface.BOLD);root.addView(title);
        TextView intro=new TextView(this);
        intro.setText("Runs controlled compute shaders on the selected Vulkan driver. Import an AdrenoTools-compatible Mesa Turnip ZIP without root or Shizuku. Driver identity is checked; failed Turnip loading never silently falls back.");
        intro.setTextSize(14);intro.setPadding(0,dp(8),0,dp(10));root.addView(intro);
        driverStatus=new TextView(this);driverStatus.setTextSize(13);
        driverStatus.setTypeface(Typeface.DEFAULT,Typeface.BOLD);driverStatus.setPadding(0,dp(6),0,dp(8));root.addView(driverStatus);

        Button importButton=new Button(this);importButton.setText("Import Mesa Turnip ZIP");root.addView(importButton);
        Button useTurnipButton=new Button(this);useTurnipButton.setText("Use imported Turnip");root.addView(useTurnipButton);
        Button useSystemButton=new Button(this);useSystemButton.setText("Use Qualcomm system driver");root.addView(useSystemButton);
        runButton=new Button(this);runButton.setText("Run GPU tests");root.addView(runButton);
        Button copyButton=new Button(this);copyButton.setText("Copy JSON report");root.addView(copyButton);
        Button shareButton=new Button(this);shareButton.setText("Share report");root.addView(shareButton);
        ScrollView scroll=new ScrollView(this);output=new TextView(this);
        output.setTextSize(12);output.setTypeface(Typeface.MONOSPACE);
        output.setText("Ready. Import a Turnip driver ZIP or keep the Qualcomm system driver selected.");
        output.setPadding(0,dp(14),0,dp(14));scroll.addView(output);
        root.addView(scroll,new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT,0,1.0f));
        setContentView(root);
        if(reportFile.isFile()){
            try(FileInputStream in=new FileInputStream(reportFile);
                ByteArrayOutputStream bytes=new ByteArrayOutputStream()){
                byte[] buffer=new byte[8192];int count;
                while((count=in.read(buffer))!=-1)bytes.write(buffer,0,count);
                lastReport=bytes.toString(StandardCharsets.UTF_8.name());
                output.setText("Last saved report / crash checkpoint:\n"+lastReport);
            }catch(Exception e){
                output.setText("Could not read the previous report: "+e.getMessage());
            }
        }

        importButton.setOnClickListener(v->pickTurnipArchive());
        useTurnipButton.setOnClickListener(v->selectTurnip());
        useSystemButton.setOnClickListener(v->selectSystemDriver());
        runButton.setOnClickListener(v->startBenchmark());
        copyButton.setOnClickListener(v->{
            if(lastReport.isEmpty()){output.setText("Run tests first.");return;}
            ClipboardManager cb=(ClipboardManager)getSystemService(Context.CLIPBOARD_SERVICE);
            cb.setPrimaryClip(ClipData.newPlainText("A840 FORGE JSON",lastReport));
            output.setText("JSON copied.\n"+reportFile.getAbsolutePath());
        });
        shareButton.setOnClickListener(v->{
            if(lastReport.isEmpty()){output.setText("Run tests first.");return;}
            Intent intent=new Intent(Intent.ACTION_SEND);intent.setType("text/plain");
            intent.putExtra(Intent.EXTRA_SUBJECT,"A840 FORGE Vulkan benchmark report");
            intent.putExtra(Intent.EXTRA_TEXT,lastReport+"\n\nSaved at: "+reportFile.getAbsolutePath());
            startActivity(Intent.createChooser(intent,"Share A840 FORGE report"));
        });
        updateDriverStatus();
    }

    private void pickTurnipArchive() {
        Intent intent=new Intent(Intent.ACTION_OPEN_DOCUMENT);
        intent.addCategory(Intent.CATEGORY_OPENABLE);intent.setType("*/*");
        intent.putExtra(Intent.EXTRA_MIME_TYPES,new String[]{"application/zip","application/octet-stream"});
        startActivityForResult(intent,REQUEST_IMPORT_TURNIP);
    }

    @Override protected void onActivityResult(int requestCode,int resultCode,Intent data) {
        super.onActivityResult(requestCode,resultCode,data);
        if(requestCode!=REQUEST_IMPORT_TURNIP||resultCode!=RESULT_OK||data==null)return;
        Uri uri=data.getData();
        if(uri==null){output.setText("No file selected.");return;}
        runButton.setEnabled(false);output.setText("Importing Turnip into app-private storage…");
        worker.execute(()->{
            String message;
            try{message=importTurnipArchive(uri);}catch(Exception e){message="Turnip import failed: "+e.getMessage();}
            final String result=message;
            runOnUiThread(()->{output.setText(result);runButton.setEnabled(true);updateDriverStatus();});
        });
    }

    private String importTurnipArchive(Uri uri) throws Exception {
        if(!driverRoot.exists()&&!driverRoot.mkdirs())throw new IllegalStateException("Cannot create private driver directory.");
        File staging=new File(driverRoot,"staging-"+System.nanoTime());
        if(!staging.mkdirs())throw new IllegalStateException("Cannot create import staging directory.");
        File extracted=new File(staging,DRIVER_LIBRARY);boolean found=false;long written=0;
        MessageDigest digest=MessageDigest.getInstance("SHA-256");
        try(InputStream raw=getContentResolver().openInputStream(uri)){
            if(raw==null)throw new IllegalStateException("Cannot open selected ZIP.");
            try(ZipInputStream zip=new ZipInputStream(new BufferedInputStream(raw))){
                ZipEntry entry;
                while((entry=zip.getNextEntry())!=null){
                    String name=entry.getName().replace('\\','/');
                    if(name.startsWith("/")||name.equals("..")||name.contains("../")||name.contains("/.."))
                        throw new IllegalArgumentException("Unsafe path in ZIP.");
                    if(!entry.isDirectory()&&DRIVER_LIBRARY.equals(new File(name).getName())){
                        if(found)throw new IllegalArgumentException("ZIP contains multiple Turnip libraries.");
                        found=true;
                        try(BufferedOutputStream out=new BufferedOutputStream(new FileOutputStream(extracted,false))){
                            byte[] buffer=new byte[65536];int count;
                            while((count=zip.read(buffer))!=-1){
                                written+=count;
                                if(written>MAX_DRIVER_BYTES)throw new IllegalArgumentException("Turnip library exceeds 128 MiB.");
                                digest.update(buffer,0,count);out.write(buffer,0,count);
                            }
                        }
                    }
                    zip.closeEntry();
                }
            }
        }catch(Exception e){deleteRecursively(staging);throw e;}
        if(!found||!extracted.isFile()||written<512*1024){
            deleteRecursively(staging);throw new IllegalArgumentException("ZIP lacks a valid-sized libvulkan_freedreno.so.");
        }
        try{validateAarch64Elf(extracted);}catch(Exception e){deleteRecursively(staging);throw e;}
        String sha=toHex(digest.digest());
        JSONObject meta=new JSONObject();meta.put("library",DRIVER_LIBRARY);meta.put("sha256",sha);meta.put("bytes",written);
        try(FileOutputStream stream=new FileOutputStream(new File(staging,"driver.json"))){
            stream.write((meta.toString(2)+"\n").getBytes(StandardCharsets.UTF_8));
        }
        File backup=new File(driverRoot,"active-old");deleteRecursively(backup);
        if(activeDriverDir.exists()&&!activeDriverDir.renameTo(backup)){
            deleteRecursively(staging);throw new IllegalStateException("Cannot back up previously imported Turnip.");
        }
        if(!staging.renameTo(activeDriverDir)){
            if(backup.exists())backup.renameTo(activeDriverDir);
            deleteRecursively(staging);throw new IllegalStateException("Cannot activate imported Turnip.");
        }
        deleteRecursively(backup);
        preferences.edit().putBoolean("use_turnip",true).putString("turnip_sha256",sha).apply();
        return "Turnip imported and selected.\nSHA-256: "+sha+"\nStored in private app data; root/Shizuku are not used.";
    }

    private void validateAarch64Elf(File file) throws Exception {
        byte[] h=new byte[20];
        try(FileInputStream in=new FileInputStream(file)){
            int at=0;while(at<h.length){int n=in.read(h,at,h.length-at);if(n<0)break;at+=n;}
        }
        if(h[0]!=0x7f||h[1]!='E'||h[2]!='L'||h[3]!='F'||h[4]!=2||h[5]!=1||
            (h[18]&255)!=0xb7||(h[19]&255)!=0)
            throw new IllegalArgumentException("Driver is not 64-bit little-endian AArch64 ELF.");
    }

    private void selectTurnip(){
        if(!activeDriverLibrary.isFile()){output.setText("Import an AdrenoTools-compatible Turnip ZIP first.");return;}
        preferences.edit().putBoolean("use_turnip",true).apply();updateDriverStatus();
        output.setText("Mesa Turnip selected. Next benchmark will use AdrenoTools custom loading.");
    }
    private void selectSystemDriver(){
        preferences.edit().putBoolean("use_turnip",false).apply();updateDriverStatus();
        output.setText("Qualcomm / Android system Vulkan driver selected.");
    }
    private void updateDriverStatus(){
        boolean use=preferences.getBoolean("use_turnip",false),available=activeDriverLibrary!=null&&activeDriverLibrary.isFile();
        if(use&&available){
            String hash=preferences.getString("turnip_sha256","");
            driverStatus.setText("Selected: Mesa Turnip (custom)\nSHA-256: "+(hash.isEmpty()?"not recorded":hash));
            runButton.setEnabled(true);
        }else if(use){
            driverStatus.setText("Turnip selected but missing. Import ZIP again.");runButton.setEnabled(false);
        }else{
            driverStatus.setText("Selected: Qualcomm / Android system Vulkan driver"+
                (available?"\nTurnip is imported and can be selected.":""));runButton.setEnabled(true);
        }
    }

    private void startBenchmark(){
        final boolean use=preferences.getBoolean("use_turnip",false);
        if(use&&!activeDriverLibrary.isFile()){
            output.setText("Selected Turnip library is missing. Import it again.");updateDriverStatus();return;
        }
        runButton.setEnabled(false);
        output.setText("Running reduced-load Vulkan diagnostics with "+(use?"Mesa Turnip":"Qualcomm system driver")+
            "…\n8,192 invocations; 2 warm-ups; 12 measured dispatches per probe.");
        final int thermal=thermalStatus();
        final String nativeLib=getApplicationInfo().nativeLibraryDir;
        final String driverDir=activeDriverDir.getAbsolutePath();
        final String sha=use?preferences.getString("turnip_sha256",""):"";
        worker.execute(()->{
            String report;
            try{
                report=nativeRun(getAssets(),reportFile.getAbsolutePath(),thermal,nativeLib,driverDir,use,sha);
                report=attachThermalStatusEnd(report,thermalStatus());
            }catch(Throwable e){
                try{
                    JSONObject error=new JSONObject();error.put("schema","a840-ondevice-vulkan-lab-v5");
                    error.put("status","error");error.put("error",e.toString());report=error.toString(2);
                }catch(Exception ignored){report="{\"schema\":\"a840-ondevice-vulkan-lab-v5\",\"status\":\"error\"}";}
            }
            final String captured=report;
            runOnUiThread(()->{
                lastReport=captured;output.setText(captured+"\n\nReport file:\n"+reportFile.getAbsolutePath());
                runButton.setEnabled(true);updateDriverStatus();
            });
        });
    }

    private String attachThermalStatusEnd(String report,int thermalEnd){
        try{
            JSONObject data=new JSONObject(report);JSONObject capture=data.optJSONObject("capture");
            if(capture==null)return report;
            capture.put("thermal_status_end",thermalEnd);String updated=data.toString(2)+"\n";
            try(FileOutputStream out=new FileOutputStream(reportFile,false)){out.write(updated.getBytes(StandardCharsets.UTF_8));}
            return updated;
        }catch(Exception ignored){return report;}
    }
    private int thermalStatus(){
        if(Build.VERSION.SDK_INT<29)return -1;
        PowerManager pm=(PowerManager)getSystemService(Context.POWER_SERVICE);
        return pm!=null?pm.getCurrentThermalStatus():-1;
    }
    private static String toHex(byte[] bytes){
        StringBuilder out=new StringBuilder(bytes.length*2);
        for(byte b:bytes)out.append(String.format(Locale.ROOT,"%02x",b&255));
        return out.toString();
    }
    private static void deleteRecursively(File file){
        if(file==null||!file.exists())return;
        File[] children=file.listFiles();if(children!=null)for(File child:children)deleteRecursively(child);
        file.delete();
    }
    private int dp(int v){return Math.round(v*getResources().getDisplayMetrics().density);}
    @Override protected void onDestroy(){if(worker!=null)worker.shutdown();super.onDestroy();}
}
