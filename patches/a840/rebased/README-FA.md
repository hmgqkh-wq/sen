# Patch matrix برای Adreno 840

این directory، patch-setهای تجمیعی rebased‌شده روی Mesa commit `6bdce2d3e53f35b3bed209688bffe83c0757b272` را نگه می‌دارد. انتخاب نام variant فقط ترکیب patch-set را مشخص می‌کند.

`manifest.json` مرجع یگانهٔ hash، اندازه و ویژگی‌های مورد انتظار است. `apply_variant.py` پیش از build hash را بررسی می‌کند و patch را با `--fuzz=0` اعمال می‌کند.

| Variant | Patch set |
|---|---|
| `upstream-minimal` | no downstream A8xx patch |
| `gen8-core` | original gen8 stack |
| `gen8-mesh-wave32` | gen8 + WinNative 0001/0002 |
| `gen8-mesh-wave32-hangfixes` | gen8 + WinNative 0001–0004 |
| `gen8-no-vbo` | gen8 + WinNative 0001–0004 + DD shuffle 0006 |
| `gen8-no-shuffle` | gen8 + WinNative 0001–0005 |
| `gen8-full` | gen8 + WinNative 0001–0005 + DD shuffle 0006 |
| `gen8-universal-plus` | `gen8-full` + عمومی‌سازی چند اصلاح مهم Turnip، مدیریت حافظهٔ CS/NIR، layout mapping، Descriptor Heap آزمایشی و opt-in اختصاصی Concurrent Binning برای A840/KGSL |

هر variant در زمان تولید روی یک snapshot پاک اعمال و patch تجمیعی آن با `fuzz=0` مجدداً اعمال شده است. این یک کنترل patch-application است، نه build/test GPU.

## به‌روزرسانی `gen8-full` — مسیر بهینه‌سازی Shuffle برای A840

نسخهٔ فعلی `gen8-full.patch` علاوه بر پشتهٔ A8xx و اصلاحات WinNative 0001–0005، مسیر `make_shuffle_mixed` را از Droid-Deck/Drivers patch 0006 اضافه می‌کند:

- برای `shuffle` با اندیس مطلق یکنواخت و مقدار ۳۲ بیتی، مسیر مستقیم `nir_read_invocation_cond_ir3` به‌جای حلقهٔ rotate استفاده می‌شود.
- برای اندیس‌های واگرا، یک مسیر ترکیبی، فراخوانی‌هایی را که منبع مطلق یا آفست نسبی مشترک دارند در یک دور سرویس می‌کند؛ برای اندازه‌های غیر از ۳۲ بیت، مسیر قبلی حفظ می‌شود.
- توابع آزمایشی و بدون محل فراخوانی `ir3_gpu_profile` و delay/register heuristics از Patch حذف شده‌اند؛ جدول واقعی دستگاه و کنترل build همچنان بر شناسهٔ KGSL برابر `0xffff44050A31` متکی است.

منبع تغییر Shuffle: [Droid-Deck/Drivers، commit `570daf3c`](https://github.com/Droid-Deck/Drivers)، در فایل `linux/0006-ir3-shuffle-broadcast.patch`. تغییر روی کد مشترک NIR/IR3 اعمال می‌شود، اما در این پروژه به build اندروید منتقل شده است. یادداشت منبع برای یک Shader محاسباتی در 007 First Light روی Adreno 840 کاهش زمان 94.6 ms به 8.4 ms را گزارش می‌کند؛ این عدد مربوط به همان Shader و سناریو است، نه افزایش FPS کلی. انتشار فعلی Droid-Deck این Patch را در leg لینوکس فهرست می‌کند؛ بنابراین نتیجهٔ گزارش‌شده را نباید تست اندروید یا Ori تلقی کرد.

Patch جدید روی snapshot دقیق Mesa با `--fuzz=0` اعمال و Feature checks آن از طریق `apply_variant.py` کنترل شده است. کامپایل CI و اجرای واقعی روی گوشی هنوز باید انجام شود؛ تا آن زمان این نسخه فقط candidate آزمایشی است.

## `gen8-universal-plus`: مسیر عمومی توسعهٔ A840

این variant روی `gen8-full` ساخته شده و علاوه بر stack گرافیکی A8xx، چند تغییر عمومی در خود Turnip را اضافه می‌کند:

- flush صحیح barrierها پیش از زنجیرهٔ dynamic rendering که بین command bufferها suspend/resume می‌شود.
- نگهداری NIR مربوط به link-time optimization به‌صورت blob سریال‌شده، نه هزاران درخت NIR زنده.
- آزادسازی command-stream BO بیش‌ازحد بزرگ هنگام reset و متناسب‌سازی اندازهٔ بعدی.
- نگاشت API descriptor-setها به hardware slotها و ردکردن setهای خالی؛ جلوگیری از overwrite و فساد layout در آرایش‌های بزرگ.
- اصلاح A2 alpha precision روی A8xx/KGSL و ارائهٔ memory type فقط-Device-Local برای برنامه‌های native؛ translation layerها در DRIRC استثنا دارند.
- پشتیبانی آزمایشی `VK_EXT_descriptor_heap` با پیش‌فرض خاموش؛ فعال‌سازی فقط با `TU_EXPERIMENTAL=descriptor_heap`.
- تکمیل embedded samplerهای مسیر mesh emulation.

### آزمایش اختیاری Concurrent Binning

پیش‌فرض امن بدون تغییر می‌ماند. روی شناسهٔ دقیق Adreno 840 با KGSL، می‌توان با `TU_A840_CONCURRENT_BINNING=1` اجازهٔ اجرای Concurrent Binning را به‌صورت opt-in فعال کرد. این مسیر در حالت پیش‌فرض فعال نیست، چون هنوز روی دستگاه کاربر اندازه‌گیری و تأیید نشده است. ابتدا یک تست کوتاه با محیط و صحنهٔ ثابت انجام بده؛ در صورت artifact تصویری، hang یا crash، متغیر را حذف کن. سود FPS تضمین‌شده نیست.

تمام تغییرات patch در برابر Mesa پین‌شده با `patch --fuzz=0` اعمال می‌شوند. موفقیت patch replay و CI جایگزین Vulkan CTS یا تست واقعی روی گوشی نیست.
