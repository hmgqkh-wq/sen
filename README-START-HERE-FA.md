# بستهٔ مرحلهٔ اجرایی A840 FORGE — IR3 UBO 64B

این بسته یک candidate واقعی در کد اجرایی Mesa/IR3 اضافه می‌کند؛ صرفاً ابزار پایش نیست.

## مسیرهای ZIP نسبت به ریشهٔ مخزن

- `.github/workflows/build-a840v2.yml` — جایگزین؛ ورودی آزمایشی جدید به Workflow اضافه شده است.
- `patches/common/apply_common.sh` — جایگزین؛ در صورت انتخاب candidate، Patch را پیش از Build اعمال می‌کند.
- `patches/a840/rebased/a840-ubo-coalesce-64.patch` — جدید؛ تغییر سه فایل IR3.
- `performance/a840-forge/apply_ubo_candidate.py` — جدید؛ اعمال امن، ممیزی و به‌روزرسانی Build fingerprint.
- `performance/a840-forge/README-UBO64-FA.md` — جدید؛ توضیح فنی و روش فعال‌سازی.
- `tests/test_a840_ubo_coalesce_candidate.py` — جدید؛ تست Patch، شناسایی GPU و fingerprint.

## اجرا

۱. ZIP را با Zip2Git روی شاخهٔ `A8xx` push کن.
۲. از Actions، Workflow با نام `Build Turnip A840v2 (pinned Mesa, strict patches)` را از شاخهٔ `A8xx` اجرا کن.
۳. `variant` را روی `gen8-universal-plus` بگذار.
۴. برای Build مرجع، `a840_ubo_coalesce_64=false`؛ برای Build آزمایشی، آن را `true` کن.

Candidate فقط روی chip ID دقیق `0xffff44050A31` فاصلهٔ ۶۴ بایتی را فعال می‌کند. A810 مقدار قبلی ۱۲۸ بایت را نگه می‌دارد و بقیهٔ GPUها صفر می‌گیرند.

## بازگشت

برای برگشت، همان Workflow را دوباره با `a840_ubo_coalesce_64=false` اجرا کن و Build مرجع را به Peanuts Native معرفی کن. Build سالم قبلی را نگه دار.

## اعتبارسنجی انجام‌شده در بسته

- تست واحدهای Candidate: ۶ مورد.
- آزمون اعمال Patch با `--fuzz=0` روی fixtureهای متناظر: موفق.
- Python syntax و Bash syntax: موفق.
- Build کامل Mesa/NDK در این محیط اجرا نشده؛ آن را GitHub Actions انجام می‌دهد.

این تغییر یک فرضیهٔ محدود و قابل‌اندازه‌گیری است، نه ادعای FPS بیشتر. تصمیم دربارهٔ نگه‌داشتن آن بعد از تست واقعی روی A840 گرفته می‌شود.
