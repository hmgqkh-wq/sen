# راهبرد آزمایش کنترل‌شده A840 FORGE

## پروفایل‌های آزمایش

از این نسخه، مسیر امن A840 چهار پروفایل مستقل دارد. همه بر پایهٔ variant پین‌شدهٔ gen8-universal-plus ساخته می‌شوند؛ بنابراین baseline به معنی درایور خام Qualcomm نیست، بلکه کنترل ثابت پروژه برای سنجش patchهای FORGE است.

| پروفایل | اجزای افزوده‌شده |
| --- | --- |
| baseline | پچ پایه، محافظ Concurrent Binning، تله‌متری opt-in؛ بدون candidateهای Compute و Graphics |
| compute | baseline به‌علاوهٔ NIR/IR3، strength reduction، unroll، SSBO LDIB، work-item ordering و scheduling |
| graphics | baseline به‌علاوهٔ LRZ/resolve، workload genome و SAGE |
| full | ترکیب compute و graphics |

GMEM allocator candidates فقط در graphics/full و UBO64 فقط در compute/full قابل فعال‌سازی هستند. متغیرهای build و cache fingerprint شامل profile می‌شوند؛ artifact و shader cache بین پروفایل‌ها اشتباه گرفته نمی‌شوند.

در push به شاخهٔ A8xx، رفتار پیش‌فرض همچنان full است تا گردش‌کار قبلی نشکند. برای ساخت کنترل‌شده از صفحهٔ Actions، workflow با نام Build Turnip A840v2 را اجرا و پروفایل را انتخاب کن.

## ارزیابی A/B تکرارشونده

فایل a840_autotune.py خروجی خام Peanuts Native را مستقیماً می‌خواند. برای هر طرف سه اجرای مستقل و حداقل ۶۰ فریم اندازه‌گیری‌شده در هر اجرا لازم است. اجراها را به ترتیب متناوب انجام بده: baseline، candidate، baseline، candidate و غیره. هر دو طرف باید بازی، صحنه، رزولوشن، نرخ نوسازی، تنظیمات گرافیکی و متغیرهای محیطی یکسان داشته باشند.

نمونه:

    python3 performance/a840-forge/a840_autotune.py evaluate \
      --baseline base-1.log --baseline base-2.log --baseline base-3.log \
      --candidate compute-1.log --candidate compute-2.log --candidate compute-3.log \
      --candidate-id compute \
      --workload-id ctr-nitro-track-01 \
      --output compute-result.json

اگر تنها یک متغیر زمان اجرا باید تغییر کند، نامش را صریحاً اضافه کن:

    --allow-env-diff TU_A840_POLICY

ارزیاب، نسبت سرعت را به‌صورت baseline / candidate گزارش می‌کند؛ عدد بزرگ‌تر از ۱ یعنی سریع‌تر. پذیرش سود GPU مستلزم بهبود p95 زمان GPU و p95 زمان فریم با حد پایین فاصلهٔ اطمینان ۹۵٪ بیش از ۱٫۰۱ است. بهبود FPS بدون بهبود GPU time به‌عنوان افزایش توان عملیاتی GPU ثبت نمی‌شود.

برای انتخاب آزمایش بعدی، نتایج evaluate را در یک آرایهٔ JSON به نام evaluations قرار بده و اجرا کن:

    python3 performance/a840-forge/a840_autotune.py suggest \
      --history history.json \
      --workload-id ctr-nitro-track-01 \
      --candidate compute --candidate graphics --candidate full

این انتخاب‌گر از UCB استفاده می‌کند: candidateهای آزمایش‌نشده را اولویت می‌دهد و پس از وجود داده، میانگین log-speedup را با پاداش اکتشاف ترکیب می‌کند. این ابزار هنوز یک مدل یادگیری عمیق نیست؛ یک انتخاب‌گر آماری قابل ممیزی و تکرارپذیر است.

## محدودیت‌های مهم

- Peanuts summary، زمان فریم و GPU را خلاصه می‌کند؛ زمان هر دستور یا شیدر را نشان نمی‌دهد.
- گزارش دمای گوشی در لاگ‌های فعلی موجود نیست؛ جفت‌های A/B باید در وضعیت حرارتی مشابه اجرا شوند.
- تعداد فریم‌های افتاده، صحت تصویر و crash باید جداگانه بررسی شوند.
- برای ادعای چندبرابرشدن سرعت، باید چند workload مستقل، چند صحنه و بهبود پایدار GPU-time ثبت شود؛ یک عدد FPS در یک بازی کافی نیست.
