package org.a840forge.riftprobe;

import android.app.Activity;
import android.content.ClipData;
import android.content.ClipboardManager;
import android.content.Intent;
import android.graphics.Typeface;
import android.os.Bundle;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;
import android.widget.Toast;

public final class MainActivity extends Activity {
    static {
        System.loadLibrary("rift_probe");
    }

    private TextView reportView;
    private ScrollView reportScroll;
    private String lastReport = "اجرای آزمون را انتخاب کن.";
    private Button kgslButton;
    private Button vulkanButton;
    private Button riftCompilerButton;
    private boolean probeRunning = false;
    private boolean probeBlocked = false;

    private native String nativeProbeJson();
    private native String nativeVulkanComputeProbeJson();
    private native String nativeRiftCompilerProbeJson();

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        final int pad = (int) (16.0f * getResources().getDisplayMetrics().density);
        LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("RIFT — آزمون KGSL و Vulkan");
        title.setTextSize(21.0f);
        content.addView(title, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView explanation = new TextView(this);
        explanation.setText(
                "سه آزمون مستقل: چرخهٔ منابع KGSL؛ اجرای Compute و زمان‌سنجی GPU در Vulkan؛ "
                + "و ریزبنچمارک Shader تولیدشده توسط کامپایلر RIFT. آزمون سوم زنجیرهٔ وابستهٔ ۱۹۲ عملیات صحیح را از IR به SPIR-V تبدیل می‌کند؛ ورودی ۱۷ از Storage Buffer خوانده می‌شود و یک warm-up به‌علاوهٔ ۶۴ dispatch زمان‌گیری‌شده اجرا می‌شوند. خروجی با محاسبهٔ مرجع CPU تطبیق داده می‌شود.\n"
                + "این بنچمارک تأخیر زنجیرهٔ محاسباتی یک invocation را همراه بارگذاری/ذخیره و barrierها می‌سنجد؛ معیار توان ALU موازی، پهنای باند حافظه یا FPS بازی نیست. فقط از بافرهای متعلق به برنامه استفاده می‌شود. در صورت cleanup_deferred=true برنامه را ببند و دوباره باز کن.");
        explanation.setTextSize(13.0f);
        explanation.setPadding(0, pad / 3, 0, pad / 2);
        content.addView(explanation);

        kgslButton = new Button(this);
        kgslButton.setText("اجرای آزمون منابع KGSL");
        content.addView(kgslButton);

        vulkanButton = new Button(this);
        vulkanButton.setText("اجرای Compute + GPU timing");
        content.addView(vulkanButton);

        riftCompilerButton = new Button(this);
        riftCompilerButton.setText("اجرای Shader تولیدشده توسط RIFT");
        content.addView(riftCompilerButton);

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
        reportLabel.setText("گزارش کامل — برای انتخاب دستی متن، روی گزارش نگه‌دار");
        reportLabel.setTextSize(12.0f);
        reportLabel.setPadding(0, pad / 2, 0, pad / 3);
        content.addView(reportLabel);

        reportView = new TextView(this);
        reportView.setTextIsSelectable(true);
        reportView.setTextSize(12.0f);
        reportView.setTypeface(Typeface.MONOSPACE);
        reportView.setPadding(pad / 2, pad / 2, pad / 2, pad / 2);
        reportView.setText(lastReport);

        reportScroll = new ScrollView(this);
        reportScroll.setFillViewport(true);
        reportScroll.setVerticalScrollBarEnabled(true);
        reportScroll.setScrollbarFadingEnabled(false);
        reportScroll.setMinimumHeight((int) (120.0f * getResources().getDisplayMetrics().density));
        reportScroll.addView(reportView);
        content.addView(reportScroll, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1.0f));

        kgslButton.setOnClickListener(view -> runProbe(0));
        vulkanButton.setOnClickListener(view -> runProbe(1));
        riftCompilerButton.setOnClickListener(view -> runProbe(2));

        copyButton.setOnClickListener(view -> {
            ClipboardManager clipboard =
                    (ClipboardManager) getSystemService(CLIPBOARD_SERVICE);
            if (clipboard == null) {
                Toast.makeText(this, "دسترسی به کلیپ‌بورد در دسترس نیست.", Toast.LENGTH_SHORT).show();
                return;
            }
            clipboard.setPrimaryClip(ClipData.newPlainText("RIFT GPU probe report", lastReport));
            Toast.makeText(this, "گزارش کامل کپی شد.", Toast.LENGTH_SHORT).show();
        });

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
        riftCompilerButton.setEnabled(enabled);
    }

    private void showReport(String report) {
        lastReport = report;
        reportView.setText(report);
        reportScroll.post(() -> reportScroll.fullScroll(View.FOCUS_DOWN));
    }

    private void runProbe(final int mode) {
        if (probeRunning || probeBlocked) return;
        probeRunning = true;
        updateButtons();

        final String runningMessage = mode == 0
                ? "آزمون KGSL در حال اجراست."
                : mode == 1
                    ? "آزمون Vulkan در حال اجراست؛ تا پایان آن برنامه را نبند."
                    : "RIFT در حال تولید و اجرای SPIR-V روی GPU است؛ تا پایان آزمون برنامه را نبند.";
        showReport(runningMessage);

        Thread worker = new Thread(() -> {
            String report;
            try {
                report = mode == 0
                        ? nativeProbeJson()
                        : mode == 1
                            ? nativeVulkanComputeProbeJson()
                            : nativeRiftCompilerProbeJson();
            } catch (Throwable error) {
                report = "{\"schema\":\"rift-probe-java-error\","
                        + "\"message\":\"" + error.getClass().getSimpleName() + "\"}";
            }
            final String completedReport = report;
            runOnUiThread(() -> {
                showReport(completedReport);
                probeRunning = false;
                if (mode != 0 && completedReport.contains("\"cleanup_deferred\":true")) {
                    reportView.append("\n\nمنابع Vulkan آزادسازی نشده‌اند؛ برنامه را ببند و دوباره باز کن.");
                    lastReport = reportView.getText().toString();
                    reportScroll.post(() -> reportScroll.fullScroll(View.FOCUS_DOWN));
                    probeBlocked = true;
                }
                updateButtons();
            });
        }, mode == 0 ? "RIFT-KGSL-Probe"
                : mode == 1 ? "RIFT-Vulkan-Probe" : "RIFT-Compiler-Probe");
        worker.start();
    }
}
