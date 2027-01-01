package org.a840forge.riftprobe;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

public final class MainActivity extends Activity {
    static {
        System.loadLibrary("rift_probe");
    }

    private TextView reportView;
    private String lastReport = "اجرای آزمون را انتخاب کن.";
    private Button kgslButton;
    private Button vulkanButton;
    private boolean probeRunning = false;
    private boolean probeBlocked = false;

    private native String nativeProbeJson();
    private native String nativeVulkanComputeProbeJson();

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        final int pad = (int) (20.0f * getResources().getDisplayMetrics().density);
        LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("RIFT — آزمون KGSL و Vulkan");
        title.setTextSize(22.0f);
        content.addView(title, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView explanation = new TextView(this);
        explanation.setText(
                "آزمون KGSL مشخصات GPU، ساخت و حذف context خالی و تخصیص/آزادسازی ۴ کیلوبایت را بررسی می‌کند.\n\n"
                + "آزمون Vulkan ابتدا مسیر را با یک dispatch گرم می‌کند و سپس یک batch محدود شامل ۶۴ dispatch از shader ثابت اجرا می‌کند. در صورت پشتیبانی صف GPU، timestamp query سخت‌افزاری زمان GPU را گزارش می‌کند. این اندازه‌گیری سربار dispatch است، نه توان ALU، پهنای باند یا FPS بازی. shader فقط مقدار 0xA840 را در بافر ۴‌بایتی متعلق به همین برنامه می‌نویسد. هیچ فایل، داده یا shader بازی خوانده یا اجرا نمی‌شود.\n\n"
                + "در صورت timeout یا از دست‌رفتن device، منابع فعال عمداً تخریب نمی‌شوند؛ برنامه را ببند و دوباره باز کن و آزمون را تکرار نکن.");
        explanation.setTextSize(14.0f);
        explanation.setPadding(0, pad / 2, 0, pad);

        content.addView(explanation);

        kgslButton = new Button(this);
        kgslButton.setText("اجرای آزمون منابع KGSL");
        content.addView(kgslButton);

        vulkanButton = new Button(this);
        vulkanButton.setText("اجرای Compute + GPU timing");
        content.addView(vulkanButton);

        Button shareButton = new Button(this);
        shareButton.setText("اشتراک گزارش JSON");
        content.addView(shareButton);

        reportView = new TextView(this);
        reportView.setTextIsSelectable(true);
        reportView.setTextSize(13.0f);
        reportView.setPadding(0, pad, 0, 0);
        reportView.setText(lastReport);

        ScrollView scroll = new ScrollView(this);
        scroll.addView(reportView);
        content.addView(scroll, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1.0f));

        kgslButton.setOnClickListener(view -> runProbe(false));
        vulkanButton.setOnClickListener(view -> runProbe(true));

        shareButton.setOnClickListener(view -> {
            Intent intent = new Intent(Intent.ACTION_SEND);
            intent.setType("text/plain");
            intent.putExtra(Intent.EXTRA_SUBJECT, "RIFT GPU probe report");
            intent.putExtra(Intent.EXTRA_TEXT, lastReport);
            startActivity(Intent.createChooser(intent, "اشتراک گزارش RIFT"));
        });

        setContentView(content);
        updateButtons();
    }

    private void updateButtons() {
        final boolean enabled = !probeRunning && !probeBlocked;
        kgslButton.setEnabled(enabled);
        vulkanButton.setEnabled(enabled);
    }

    private void runProbe(final boolean vulkan) {
        if (probeRunning || probeBlocked) return;
        probeRunning = true;
        updateButtons();
        reportView.setText(vulkan
                ? "آزمون Vulkan در حال اجراست؛ تا پایان آن برنامه را نبند."
                : "آزمون KGSL در حال اجراست.");

        Thread worker = new Thread(() -> {
            String report;
            try {
                report = vulkan ? nativeVulkanComputeProbeJson() : nativeProbeJson();
            } catch (Throwable error) {
                report = "{\"schema\":\"rift-probe-java-error\","
                        + "\"message\":\"" + error.getClass().getSimpleName() + "\"}";
            }
            final String completedReport = report;
            runOnUiThread(() -> {
                lastReport = completedReport;
                reportView.setText(completedReport);
                probeRunning = false;
                if (vulkan && completedReport.contains("\"cleanup_deferred\":true")) {
                    probeBlocked = true;
                    reportView.append("\n\nمنابع Vulkan آزادسازی نشده‌اند؛ برنامه را ببند و دوباره باز کن.");
                }
                updateButtons();
            });
        }, vulkan ? "RIFT-Vulkan-Probe" : "RIFT-KGSL-Probe");
        worker.start();
    }
}
