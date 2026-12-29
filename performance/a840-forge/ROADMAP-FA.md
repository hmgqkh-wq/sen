# نقشهٔ راه A840 FORGE

## مأموریت

ساخت شاخهٔ آزمایشی Turnip برای Adreno 840 که با دادهٔ واقعی از GPU، عملکرد بیشتر را با حفظ صحت رندر، پایداری و رفتار حرارتی مناسب به دست آورد. هیچ افزایش FPS یا کاهش مصرف انرژی بدون اندازه‌گیری معتبر ادعا نمی‌شود.

## خط مبنای فعلی

- Build موفق `gen8-universal-plus` و اجرای واقعی گزارش‌شده روی OnePlus 15.
- کاربر بهبود عملکرد اندک، گرمای بسیار کم و نبود خطای گرافیکی را گزارش کرده است.
- این مشاهده تأیید کیفی است؛ هنوز اندازه‌گیری کنترل‌شدهٔ انرژی یا عملکرد نیست.
- Workload Genome فعلی دادهٔ نرمال‌شده را تحلیل می‌کند؛ نمونهٔ آن دادهٔ ساختگی است.

## مراحل توسعه

### 1. GPU observability — در حال اجرا

- گرفتن Turnip `u_trace` به JSON.
- جفت‌کردن start/end رویدادهای Render Pass و Compute با timestamp خود GPU.
- حفظ provenance شامل شناسهٔ دقیق GPU، commit، variant و بازی.
- جدا نگه‌داشتن GPU interval، batch trace span، FPS خروجی و نرخ فریم تولیدشده.

### 2. Counterfactual Optimization Engine

- ساخت baseline از workloadهای واقعی و traceهای تکرارپذیر.
- آزمایش یک متغیر/patch در هر candidate.
- امتیازدهی به عملکرد، صحت، پایداری و هزینهٔ انرژی/حرارت؛ رد candidateهایی که correctness را نقض می‌کنند.
- هیچ threshold یا tuning ثابت بدون اندازه‌گیری سخت‌افزار A840 hard-code نمی‌شود.

### 3. Slice Interference Intelligence

- ابتدا شناسایی دقیق SKU و منابعی که kernel/driver واقعاً افشا می‌کند.
- استفاده از counterهای معتبر فقط در صورت دسترسی و تعریف مستند.
- عدم استنتاج تعداد Slice فعال یا utilization هر Slice از نام Adreno 840 یا از GPU busy کلی.

### 4. Shader Compiler Evolution Lab

- ربط‌دادن Shader hash و stage به trace/workload.
- بررسی IR3/NIR، فشار رجیستر، spill و کد ماشین با دادهٔ قابل‌دسترسی.
- هر تغییر compiler با تست صحت و workloadهای واقعی؛ تغییرات A810 به A840 تعمیم داده نمی‌شوند.

### 5. GMEM / Binning / Tile Memory

- ممیزی مسیرهای GMEM، sysmem، UBWC و Binning در Mesa pin شده.
- آزمون سیاست‌ها با telemetry و سناریوهای رندر واقعی.
- HPM، GMEM و tile-memory extension مفاهیم جدا هستند؛ صرف اعلام یک Vulkan extension به معنی پیاده‌سازی قابلیت نیست.

## معیار پذیرش هر مرحله

1. کد و patch روی commit دقیق Mesa اعمال شوند.
2. تست خودکار و Build کامل موفق باشد.
3. بازی بدون خرابی گرافیکی و Device Lost اجرا شود.
4. رفتار حرارتی و پایداری حفظ شود.
5. ادعای عملکرد فقط از دادهٔ مرتبط و قابل‌تفسیر پشتیبانی شود.

## تصمیم فعلی

`gen8-universal-plus` مرجع سالم فعلی است و بدون دلیل مهندسی تغییر نمی‌کند. این گام، ابزار تحلیل u_trace را اضافه می‌کند؛ هنوز هیچ کد اجرایی درایور یا سیاست GPU را تغییر نمی‌دهد.
