package org.a840forge.riftprobe;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.content.IntentFilter;
import android.os.BatteryManager;
import android.os.Build;
import android.os.Bundle;
import android.os.PowerManager;
import android.os.SystemClock;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

import org.json.JSONArray;
import org.json.JSONException;
import org.json.JSONObject;

import java.io.BufferedReader;
import java.io.FileReader;

public final class MainActivity extends Activity {
    static {
        System.loadLibrary("rift_probe");
    }

    private static final String APP_VERSION = "0.21.6";

    private TextView reportView;
    private ScrollView reportScroll;
    private String lastReport = "گزارش جامع هنوز اجرا نشده است.";
    private Button characterizeButton;
    private boolean probeRunning = false;
    private boolean probeBlocked = false;

    private native String nativeProbeJson();
    private native String nativeVulkanComputeProbeJson();
    private native String nativeRiftCompilerProbeJson();
    private native String nativeRiftParallelAluProbeJson();

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        final int pad = (int) (16.0f * getResources().getDisplayMetrics().density);
        LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("RIFT — گزارش جامع سخت‌افزار و Runtime");
        title.setTextSize(21.0f);
        content.addView(title, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView explanation = new TextView(this);
        explanation.setText(
                "این دکمه یک‌بار اطلاعات KGSL، کرنل، Vulkan، کامپایلر RIFT، "
                + "اجرای موازی، وضعیت حرارتی و فرکانس‌های قابل‌خواندن را جمع می‌کند. "
                + "پس از پایان فقط گزارش کامل را کپی کن.");
        explanation.setTextSize(13.0f);
        explanation.setPadding(0, pad / 3, 0, pad / 2);
        content.addView(explanation);

        characterizeButton = new Button(this);
        characterizeButton.setText("اجرای یک‌بارهٔ گزارش جامع RIFT");
        content.addView(characterizeButton);

        LinearLayout actionRow = new LinearLayout(this);
        actionRow.setOrientation(LinearLayout.HORIZONTAL);

        Button copyButton = new Button(this);
        copyButton.setText("کپی گزارش کامل");
        actionRow.addView(copyButton, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.0f));

        Button shareButton = new Button(this);
        shareButton.setText("اشتراک‌گذاری");
        actionRow.addView(shareButton, new LinearLayout.LayoutParams(
                0, ViewGroup.LayoutParams.WRAP_CONTENT, 1.0f));
        content.addView(actionRow);

        TextView reportLabel = new TextView(this);
        reportLabel.setText("گزارش جامع — متن کامل قابل انتخاب است");
        reportLabel.setTextSize(12.0f);
        reportLabel.setPadding(0, pad / 2, 0, pad / 3);
        content.addView(reportLabel);

        reportView = new TextView(this);
        reportView.setTextIsSelectable(true);
        reportView.setTextSize(12.0f);
        reportView.setTypeface(android.graphics.Typeface.MONOSPACE);
        reportView.setPadding(pad / 2, pad / 2, pad / 2, pad / 2);
        reportView.setText(lastReport);

        reportScroll = new ScrollView(this);
        reportScroll.setFillViewport(true);
        reportScroll.setVerticalScrollBarEnabled(true);
        reportScroll.setScrollbarFadingEnabled(false);
        reportScroll.setMinimumHeight((int) (120.0f * getResources().getDisplayMetrics().density));
        reportScroll.addView(reportView);
        content.addView(reportScroll, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT,
                (int) (300.0f * getResources().getDisplayMetrics().density)));

        characterizeButton.setOnClickListener(view -> runCharacterization());

        copyButton.setOnClickListener(view -> {
            ClipboardManager clipboard =
                    (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
            if (clipboard == null) {
                Toast.makeText(this, "دسترسی به کلیپ‌بورد در دسترس نیست.", Toast.LENGTH_SHORT).show();
                return;
            }
            clipboard.setPrimaryClip(ClipData.newPlainText("RIFT full characterization", lastReport));
            Toast.makeText(this, "گزارش کامل کپی شد.", Toast.LENGTH_SHORT).show();
        });

        shareButton.setOnClickListener(view -> {
            Intent intent = new Intent(Intent.ACTION_SEND);
            intent.setType("text/plain");
            intent.putExtra(Intent.EXTRA_SUBJECT, "RIFT full device characterization");
            intent.putExtra(Intent.EXTRA_TEXT, lastReport);
            startActivity(Intent.createChooser(intent, "اشتراک گزارش RIFT"));
        });

        ScrollView pageScroll = new ScrollView(this);
        pageScroll.setFillViewport(true);
        pageScroll.setVerticalScrollBarEnabled(true);
        pageScroll.setScrollbarFadingEnabled(false);
        pageScroll.addView(content, new ScrollView.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        setContentView(pageScroll);
        updateButtons();
    }

    private void updateButtons() {
        characterizeButton.setEnabled(!probeRunning && !probeBlocked);
    }

    private void showReport(String report) {
        lastReport = report;
        reportView.setText(report);
        reportScroll.post(() -> reportScroll.fullScroll(View.FOCUS_DOWN));
    }

    private interface ProbeCall {
        String run();
    }

    private void runCharacterization() {
        if (probeRunning || probeBlocked) return;
        probeRunning = true;
        updateButtons();
        showReport(
                "گزارش جامع در حال اجراست: KGSL، Vulkan، کامپایلر RIFT و اجرای موازی. "
                + "برنامه را تا پایان نبند.");

        Thread worker = new Thread(() -> {
            String report;
            try {
                report = buildCharacterizationReport().toString(2);
            } catch (Throwable error) {
                JSONObject failure = new JSONObject();
                try {
                    failure.put("schema", "rift-device-characterization-v1");
                    failure.put("stage", "report_generation_failed");
                    failure.put("error", error.getClass().getSimpleName());
                    failure.put("message", String.valueOf(error.getMessage()));
                } catch (JSONException ignored) {
                    // The fixed fallback below remains valid JSON.
                }
                report = failure.toString();
            }

            final String completedReport = report;
            runOnUiThread(() -> {
                showReport(completedReport);
                probeRunning = false;
                if (completedReport.contains("\"cleanup_deferred\": true")
                        || completedReport.contains("\"cleanup_deferred\":true")) {
                    reportView.append(
                            "\n\nمنابع Vulkan آزادسازی نشده‌اند؛ برنامه را ببند و دوباره باز کن.");
                    lastReport = reportView.getText().toString();
                    reportScroll.post(() -> reportScroll.fullScroll(View.FOCUS_DOWN));
                    probeBlocked = true;
                }
                updateButtons();
            });
        }, "RIFT-Full-Characterization");
        worker.start();
    }

    private JSONObject buildCharacterizationReport() throws JSONException {
        final long started = SystemClock.elapsedRealtime();
        JSONObject root = new JSONObject();
        root.put("schema", "rift-device-characterization-v1");
        root.put("stage", "collecting");
        root.put("app_version", APP_VERSION);
        root.put("started_at_unix_ms", System.currentTimeMillis());
        root.put("purpose",
                "One-shot device, kernel, KGSL, Vulkan and RIFT compiler characterization; "
                + "not proof of a standalone native Adreno ICD.");

        root.put("environment_before", environmentSnapshot());

        JSONObject sections = new JSONObject();
        JSONArray executionOrder = new JSONArray();
        executionOrder.put("kgsl_direct_runtime");
        captureSection(sections, "kgsl_direct_runtime", this::nativeProbeJson);

        executionOrder.put("vulkan_baseline_compute");
        captureSection(sections, "vulkan_baseline_compute", this::nativeVulkanComputeProbeJson);

        executionOrder.put("rift_serial_compiler");
        captureSection(sections, "rift_serial_compiler", this::nativeRiftCompilerProbeJson);

        executionOrder.put("rift_parallel_alu_and_memory");
        captureSection(sections, "rift_parallel_alu_and_memory", this::nativeRiftParallelAluProbeJson);

        root.put("execution_order", executionOrder);
        root.put("sections", sections);
        root.put("environment_after", environmentSnapshot());
        root.put("total_elapsed_ms", SystemClock.elapsedRealtime() - started);
        root.put("stage", "completed");
        root.put("all_sections_returned_json", true);
        root.put("interpretation_limits", new JSONArray()
                .put("Unreadable sysfs telemetry is reported as unavailable; no privileged data is inferred.")
                .put("Vendor pipeline representations remain opaque unless their format is independently identified.")
                .put("The KGSL command-processor smoke test is not shader execution.")
                .put("Vulkan shader execution in this probe still uses the Android system Vulkan driver.")
                .put("A later native A840 backend change still requires one on-device execution check."));
        return root;
    }

    private void captureSection(
            JSONObject sections,
            String name,
            ProbeCall probe) throws JSONException {
        final long started = SystemClock.elapsedRealtime();
        try {
            String raw = probe.run();
            JSONObject section;
            try {
                section = new JSONObject(raw);
            } catch (JSONException parseError) {
                section = new JSONObject();
                section.put("stage", "invalid_json");
                section.put("raw_report", raw == null ? JSONObject.NULL : raw);
                section.put("parse_error", parseError.getClass().getSimpleName());
            }
            section.put("host_elapsed_ms", SystemClock.elapsedRealtime() - started);
            sections.put(name, section);
        } catch (Throwable error) {
            JSONObject failed = new JSONObject();
            failed.put("stage", "probe_call_failed");
            failed.put("error", error.getClass().getSimpleName());
            failed.put("message", String.valueOf(error.getMessage()));
            failed.put("host_elapsed_ms", SystemClock.elapsedRealtime() - started);
            sections.put(name, failed);
        }
    }

    private JSONObject environmentSnapshot() throws JSONException {
        JSONObject environment = new JSONObject();
        environment.put("captured_at_unix_ms", System.currentTimeMillis());
        environment.put("manufacturer", Build.MANUFACTURER);
        environment.put("model", Build.MODEL);
        environment.put("device", Build.DEVICE);
        environment.put("product", Build.PRODUCT);
        environment.put("board", Build.BOARD);
        environment.put("hardware", Build.HARDWARE);
        environment.put("build_id", Build.ID);
        environment.put("fingerprint", Build.FINGERPRINT);
        environment.put("android_release", Build.VERSION.RELEASE);
        environment.put("sdk_int", Build.VERSION.SDK_INT);
        environment.put("security_patch", Build.VERSION.SECURITY_PATCH);
        environment.put("supported_abis", new JSONArray());
        JSONArray abis = environment.getJSONArray("supported_abis");
        for (String abi : Build.SUPPORTED_ABIS) abis.put(abi);
        environment.put("available_processors", Runtime.getRuntime().availableProcessors());
        environment.put("process_64_bit", android.os.Process.is64Bit());

        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.S) {
            environment.put("soc_manufacturer", Build.SOC_MANUFACTURER);
            environment.put("soc_model", Build.SOC_MODEL);
        } else {
            environment.put("soc_manufacturer", JSONObject.NULL);
            environment.put("soc_model", JSONObject.NULL);
        }

        JSONObject thermal = new JSONObject();
        PowerManager powerManager = (PowerManager) getSystemService(POWER_SERVICE);
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q && powerManager != null) {
            int status = powerManager.getCurrentThermalStatus();
            thermal.put("available", true);
            thermal.put("status", status);
            thermal.put("status_name", thermalStatusName(status));
        } else {
            thermal.put("available", false);
        }

        Intent battery = registerReceiver(
                null, new IntentFilter(Intent.ACTION_BATTERY_CHANGED));
        if (battery != null && battery.hasExtra(BatteryManager.EXTRA_TEMPERATURE)) {
            int deciCelsius = battery.getIntExtra(BatteryManager.EXTRA_TEMPERATURE, -1);
            thermal.put("battery_temperature_deci_celsius", deciCelsius);
            thermal.put("battery_temperature_celsius",
                    deciCelsius >= 0 ? deciCelsius / 10.0 : JSONObject.NULL);
        }
        environment.put("thermal_and_battery", thermal);

        JSONObject sysfs = new JSONObject();
        String[] nodes = {
                "/sys/class/kgsl/kgsl-3d0/gpuclk",
                "/sys/class/kgsl/kgsl-3d0/max_gpuclk",
                "/sys/class/kgsl/kgsl-3d0/min_gpuclk",
                "/sys/class/kgsl/kgsl-3d0/devfreq/cur_freq",
                "/sys/class/kgsl/kgsl-3d0/devfreq/max_freq",
                "/sys/class/kgsl/kgsl-3d0/devfreq/min_freq",
                "/sys/class/kgsl/kgsl-3d0/devfreq/available_frequencies"
        };
        for (String path : nodes) sysfs.put(path, readSysfsNode(path));
        environment.put("kgsl_sysfs_telemetry", sysfs);
        return environment;
    }

    private JSONObject readSysfsNode(String path) throws JSONException {
        JSONObject value = new JSONObject();
        value.put("path", path);
        try (BufferedReader reader = new BufferedReader(new FileReader(path))) {
            String line = reader.readLine();
            value.put("readable", line != null);
            value.put("value", line == null ? JSONObject.NULL : line.trim());
        } catch (Exception error) {
            value.put("readable", false);
            value.put("value", JSONObject.NULL);
            value.put("error", error.getClass().getSimpleName());
        }
        return value;
    }

    private static String thermalStatusName(int status) {
        switch (status) {
            case 0: return "none";
            case 1: return "light";
            case 2: return "moderate";
            case 3: return "severe";
            case 4: return "critical";
            case 5: return "emergency";
            case 6: return "shutdown";
            default: return "unknown";
        }
    }
}
