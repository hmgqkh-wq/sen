package org.a840forge.lab;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.content.Context;
import android.content.res.AssetManager;
import android.graphics.Typeface;
import android.os.Build;
import android.os.Bundle;
import android.os.PowerManager;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.File;
import java.io.FileOutputStream;
import java.nio.charset.StandardCharsets;
import org.json.JSONObject;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

public final class MainActivity extends Activity {
    static {
        System.loadLibrary("a840lab");
    }

    private native String nativeRun(AssetManager assets, String reportPath, int thermalStatus);

    private ExecutorService worker;
    private TextView output;
    private Button runButton;
    private String lastReport = "";
    private File reportFile;

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        worker = Executors.newSingleThreadExecutor();
        File baseDir = getExternalFilesDir(null);
        reportFile = new File(baseDir != null ? baseDir : getFilesDir(), "a840-forge-report.json");

        LinearLayout root = new LinearLayout(this);
        root.setOrientation(LinearLayout.VERTICAL);
        root.setPadding(dp(18), dp(18), dp(18), dp(18));

        TextView title = new TextView(this);
        title.setText("A840 FORGE — Vulkan Shader Lab");
        title.setTextSize(21);
        title.setTypeface(Typeface.DEFAULT, Typeface.BOLD);
        root.addView(title);

        TextView introduction = new TextView(this);
        introduction.setText(
                "Runs four controlled compute shaders on the device Vulkan driver. " +
                "GPU timestamps and correctness checks are recorded separately from CPU submit/wait time. " +
                "The app reports the actual driver name; it will not assume that the system driver is Turnip."
        );
        introduction.setTextSize(14);
        introduction.setPadding(0, dp(8), 0, dp(12));
        root.addView(introduction);

        runButton = new Button(this);
        runButton.setText("Run GPU tests");
        root.addView(runButton);

        Button copyButton = new Button(this);
        copyButton.setText("Copy JSON report");
        root.addView(copyButton);

        Button shareButton = new Button(this);
        shareButton.setText("Share report");
        root.addView(shareButton);

        ScrollView scroll = new ScrollView(this);
        output = new TextView(this);
        output.setTextSize(12);
        output.setTypeface(Typeface.MONOSPACE);
        output.setText("Ready. Keep the phone thermally stable and close GPU-heavy apps before benchmarking.");
        output.setPadding(0, dp(14), 0, dp(14));
        scroll.addView(output);
        LinearLayout.LayoutParams scrollParams =
                new LinearLayout.LayoutParams(LinearLayout.LayoutParams.MATCH_PARENT, 0, 1.0f);
        root.addView(scroll, scrollParams);
        setContentView(root);

        runButton.setOnClickListener(v -> startBenchmark());

        copyButton.setOnClickListener(v -> {
            if (lastReport.isEmpty()) {
                output.setText("Run the tests first.");
                return;
            }
            ClipboardManager clipboard = (ClipboardManager) getSystemService(Context.CLIPBOARD_SERVICE);
            clipboard.setPrimaryClip(ClipData.newPlainText("A840 FORGE JSON", lastReport));
            output.setText("JSON copied to clipboard.\n" + reportFile.getAbsolutePath());
        });

        shareButton.setOnClickListener(v -> {
            if (lastReport.isEmpty()) {
                output.setText("Run the tests first.");
                return;
            }
            Intent intent = new Intent(Intent.ACTION_SEND);
            intent.setType("text/plain");
            intent.putExtra(Intent.EXTRA_SUBJECT, "A840 FORGE Vulkan benchmark report");
            intent.putExtra(Intent.EXTRA_TEXT, lastReport + "\n\nSaved at: " + reportFile.getAbsolutePath());
            startActivity(Intent.createChooser(intent, "Share A840 FORGE report"));
        });
    }

    private void startBenchmark() {
        runButton.setEnabled(false);
        output.setText(
                "Running Vulkan compute probes…\n" +
                "Do not switch apps or connect a charger during this capture."
        );
        final int thermal = thermalStatus();
        worker.execute(() -> {
            String result;
            try {
                result = nativeRun(getAssets(), reportFile.getAbsolutePath(), thermal);
                result = attachThermalStatusEnd(result, thermalStatus());
            } catch (Throwable error) {
                result = "{\"schema\":\"a840-ondevice-vulkan-lab-v2\",\"error\":\"" +
                        error.toString().replace("\"", "'") + "\"}";
            }
            final String captured = result;
            runOnUiThread(() -> {
                lastReport = captured;
                output.setText(captured + "\n\nReport file:\n" + reportFile.getAbsolutePath());
                runButton.setEnabled(true);
            });
        });
    }

    private String attachThermalStatusEnd(String report, int thermalEnd) {
        try {
            JSONObject payload = new JSONObject(report);
            JSONObject capture = payload.optJSONObject("capture");
            if (capture == null) return report;
            capture.put("thermal_status_end", thermalEnd);
            String updated = payload.toString(2) + "\\n";
            try (FileOutputStream stream = new FileOutputStream(reportFile, false)) {
                stream.write(updated.getBytes(StandardCharsets.UTF_8));
            }
            return updated;
        } catch (Exception error) {
            return report;
        }
    }

    private int thermalStatus() {
        if (Build.VERSION.SDK_INT < 29) return -1;
        PowerManager manager = (PowerManager) getSystemService(Context.POWER_SERVICE);
        return manager != null ? manager.getCurrentThermalStatus() : -1;
    }

    private int dp(int value) {
        return Math.round(value * getResources().getDisplayMetrics().density);
    }

    @Override
    protected void onDestroy() {
        if (worker != null) worker.shutdown();
        super.onDestroy();
    }
}
