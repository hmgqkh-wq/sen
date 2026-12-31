# امکان‌سنجی Android و KGSL

## واقعیت‌های عملیاتی

- APK عادی نمی‌تواند درایور Vulkan سراسری سیستم را جایگزین کند.
- بارگذاری درایور سفارشی فقط وقتی ممکن است که میزبان/لانچر مسیر بارگذاری را فراهم کند.
- دسترسی اپ عادی به /dev/kgsl-3d0 وابسته به permission و SELinux همان firmware است.
- بازشدن node یا خواندن DEVICE_INFO به معنی اجازهٔ context creation، تخصیص حافظه یا ارسال فرمان نیست.

## Probe v3

APK فعلی روی arm64-v8a این مراحل محدود را انجام می‌دهد:

1. بازکردن /dev/kgsl-3d0.
2. خواندن KGSL_PROP_DEVICE_INFO و تلاش اختیاری برای خواندن نسخهٔ درایور.
3. تلاش برای ساخت یک context خالی از نوع Vulkan با flagهای KGSL_CONTEXT_PREAMBLE و KGSL_CONTEXT_NO_GMEM_ALLOC و بلافاصله destroy کردن آن.
4. تخصیص یک buffer با اندازهٔ ۴ KiB از طریق allocation ID و آزادسازی همان ID.
5. بستن file descriptor.

دو flag context مطابق قرارداد UAPI در KGSLهای جدید Adreno هستند. برخی پیاده‌سازی‌ها ساخت context را بدون PREAMBLE و NO_GMEM_ALLOC رد می‌کنند؛ موفقیت این مرحله همچنان باید روی firmware واقعی اندازه‌گیری شود. این context هیچ command buffer دریافت نمی‌کند.

## محدودهٔ ایمنی و تفسیر

- هیچ mmap، نوشتن در حافظه، ارسال command buffer یا Vulkan Instance/Device creation انجام نمی‌شود.
- نتیجهٔ context و حافظه به‌صورت مستقل ثبت می‌شود؛ lifecycle_complete فقط وقتی true است که هر دو مرحلهٔ create/destroy یا alloc/free متناظر موفق باشند.
- اگر destroy یا free شکست بخورد، errno و ID مرتبط در JSON حفظ می‌شود. بستن descriptor پایان عملیات است، اما failure در مرحلهٔ destroy/free همچنان در گزارش شکست lifecycle باقی می‌ماند.
- موفقیت هر دو lifecycle فقط اجازهٔ همین عملیات محدود را برای UID اپ ثابت می‌کند؛ command submission، Vulkan ICD loading یا اجرای بازی را ثابت نمی‌کند.
- GMEM base/size صرفاً metadata برگشتی از KGSL است و معادل Vulkan heap قابل تخصیص یا tile-memory heap نیست.

## وابستگی

Probe به Root، Shizuku، ADB یا لاگ‌گیری خارجی نیاز ندارد. گزارش JSON داخل اپ تولید و از Android Sharesheet قابل اشتراک است. ساخت موفق APK در CI، جایگزین اجرای آن روی OnePlus 15 نیست.
