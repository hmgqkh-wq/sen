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

    private native String nativeProbeJson();

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);

        final int pad = (int) (20.0f * getResources().getDisplayMetrics().density);
        LinearLayout content = new LinearLayout(this);
        content.setOrientation(LinearLayout.VERTICAL);
        content.setPadding(pad, pad, pad, pad);

        TextView title = new TextView(this);
        title.setText("RIFT — آزمون منابع KGSL");
        title.setTextSize(22.0f);
        content.addView(title, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));

        TextView explanation = new TextView(this);
        explanation.setText("این آزمون مشخصات GPU را می‌خواند، یک context خالی با نوع Vulkan "
                + "می‌سازد و فوراً می‌بندد، سپس فقط ۴ کیلوبایت حافظهٔ GPU تخصیص می‌دهد "
                + "و آزاد می‌کند. هیچ فرمانی به GPU ارسال نمی‌شود، حافظه map یا نوشته "
                + "نمی‌شود و Vulkan Instance/Device ساخته نمی‌شود.");
        explanation.setTextSize(15.0f);
        explanation.setPadding(0, pad / 2, 0, pad);
        content.addView(explanation);

        Button runButton = new Button(this);
        runButton.setText("اجرای آزمون منابع KGSL");
        content.addView(runButton);

        Button shareButton = new Button(this);
        shareButton.setText("اشتراک گزارش JSON");
        content.addView(shareButton);

        reportView = new TextView(this);
        reportView.setTextIsSelectable(true);
        reportView.setTextSize(14.0f);
        reportView.setPadding(0, pad, 0, 0);
        reportView.setText(lastReport);

        ScrollView scroll = new ScrollView(this);
        scroll.addView(reportView);
        content.addView(scroll, new LinearLayout.LayoutParams(
                ViewGroup.LayoutParams.MATCH_PARENT, 0, 1.0f));

        runButton.setOnClickListener(view -> {
            lastReport = nativeProbeJson();
            reportView.setText(lastReport);
        });

        shareButton.setOnClickListener(view -> {
            Intent intent = new Intent(Intent.ACTION_SEND);
            intent.setType("text/plain");
            intent.putExtra(Intent.EXTRA_SUBJECT, "RIFT KGSL resource probe report");
            intent.putExtra(Intent.EXTRA_TEXT, lastReport);
            startActivity(Intent.createChooser(intent, "اشتراک گزارش RIFT"));
        });

        setContentView(content);
    }
}
