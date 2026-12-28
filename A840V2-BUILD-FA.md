# ساخت اختصاصی Turnip برای Adreno 840

## هدف و دامنه

این پروژه اکنون دو مسیر ساخت دارد:

- مسیر قدیمی: برای buildهای عمومی A6xx/A7xx، Linux، Wayland و perf حفظ شده و از `build_turnip_legacy.sh` اجرا می‌شود.
- مسیر سخت‌گیرانه A840v2: فقط وقتی `A840V2_SAFE_PIPELINE=1` تنظیم شود فعال می‌شود. در GitHub Actions همین مسیر اجرا می‌شود.

این تفکیک مانع از آن می‌شود که تغییرات آزمایشی A840 رفتار workflowهای دیگر را ناخواسته تغییر دهند.

## سورس و بازتولیدپذیری

- commit ثابت Mesa: `6bdce2d3e53f35b3bed209688bffe83c0757b272`
- SHA-256 آرشیو Mesa: `fd128d8bd7de88aca83ef914c581004f27774eba5a37cce20333f18204ca71d8`
- سورس کامل در دو فایل `mesa-source.tar.gz.part1` و `mesa-source.tar.gz.part2` نگهداری می‌شود.
- workflow ابتدا `python3 rebuild_mesa_source.py` را اجرا می‌کند؛ اسکریپت وجود هر دو بخش، اندازه و SHA-256 را کنترل می‌کند. فقط پس از تطبیق hash اجازه استخراج و build داده می‌شود.
- هر variant روی runner تمیز و یک کپی مستقل از سورس پین‌شده اجرا می‌شود؛ هیچ پچ از variant قبلی باقی نمی‌ماند.

## زنجیرهٔ پچ fail-closed

فایل‌های اصلی قبلی حفظ شده‌اند:

- `build_turnip_legacy.sh`
- `patches/common/apply_common_legacy.sh`

فایل‌های فعلی `build_turnip.sh` و `patches/common/apply_common.sh` فقط dispatch می‌کنند: در حالت A840 مسیر جدید و در حالت عادی مسیر قدیمی اجرا می‌شود.

در مسیر A840:
- variant فقط از `patches/a840/rebased/manifest.json` انتخاب می‌شود.
- SHA-256 و اندازهٔ patch قبل از اعمال کنترل می‌شود.
- patch با `patch --fuzz=0 --forward` اعمال می‌شود.
- هر خطا، فایل `.rej` یا `.orig`، اختلاف ویژگی‌های مورد انتظار یا تغییر پروفایل A840 ساخت را متوقف می‌کند.
- حداقل API اندروید برای لینک native روی 34 تنظیم شده و `platform-sdk-version` مخصوص Mesa روی 36 است؛ هرکدام فقط یک بار در تنظیمات وارد می‌شوند. مقدار `minApi` در `meta.json` با حداقل API native یعنی 34 هماهنگ است.
- پروفایل KGSL `0xffff44050A31`، 18 MiB GMEM، شش CCU، سه slice، 32 KiB compute shared memory و `supports_double_threadsize=False` کنترل می‌شود.
- برای هر ترکیب سورس و patch-set یک fingerprint مستقل به Mesa داده می‌شود تا cache identity بین variantها یکسان نباشد. شناسهٔ واقعی Mesa همچنان در manifest ثبت می‌شود و Git مصنوعی در سورس ساخته نمی‌شود.

## پروفایل عمومی A840 — ThinLTO و Shader Cache با Zstandard

از این نسخه، مسیر A840 فقط به Zlib محدود نیست. فایل `subprojects/zstd.wrap` در snapshot پین‌شدهٔ Mesa، Zstandard `1.6.0` را با SHA-256 سورس زیر معرفی می‌کند:

- Source SHA-256: `2ba599ae2a257976278e7e71e998433a387bfd18aa7b78678229fd5d84f5e9b8`
- WrapDB patch SHA-256: `bc4cf73f66cb22234dfcb5ed994f43aa77c12f1382f7584a93ef83893cad5200`

Builder با `--force-fallback-for=libzstd` اجازه نمی‌دهد کتابخانهٔ x86_64 میزبان وارد خروجی Android شود؛ Zstandard را به شکل static و برای AArch64 می‌سازد. `-Dshader-cache=enabled` و `-Dshader-cache-default=true` نیز صریح هستند. علاوه بر آن، `-Db_lto=true` و `-Db_lto_mode=thin`، ThinLTO را برای لینک کل درایور فعال می‌کنند؛ این بهینه‌سازی candidate است و سود یا زیان runtime آن باید با build بدون LTO مقایسه شود. Zlib از NDK AArch64 همچنان به‌عنوان وابستگی جداگانه حفظ می‌شود، اما کد `util/compress.c` در صورت وجود `HAVE_ZSTD` مسیر Zstandard را انتخاب می‌کند.

این پروفایل مسیر فشرده‌سازی cache شیدر را به Zstandard تغییر می‌دهد و ThinLTO را برای بهینه‌سازی بین‌ماژولی کد native فعال می‌کند؛ **هیچ‌کدام به‌تنهایی افزایش FPS یا کاهش stutter در هر بازی را تضمین نمی‌کنند**. مزیت واقعی باید با cache سرد/گرم و تکرارهای یکسان روی گوشی سنجیده شود. Build manifest نسخهٔ Zstandard، شناسهٔ پروفایل و نوع لینک را ثبت می‌کند. خود `meta.json` همچنان فقط فیلدهای شناخته‌شدهٔ بستهٔ AdrenoTools را دارد.

شناسهٔ cache Mesa اکنون بر اساس Mesa commit، patch hash و پروفایل کامل Build، شامل Zstandard، Shader Cache و ThinLTO ساخته می‌شود؛ تغییر هرکدام نمی‌تواند به‌اشتباه از cache هویتی build قبلی استفاده کند.

## variantهای موجود

| Variant | ترکیب |
|---|---|
| `upstream-minimal` | سورس پین‌شده بدون پچ اختصاصی A8xx؛ خط مبنای مقایسه |
| `gen8-core` | فقط stack اصلی `a8xx_gen8.patch` با اصلاحات صریح A840 |
| `gen8-mesh-wave32` | core به‌علاوه mesh و subgroup |
| `gen8-mesh-wave32-hangfixes` | mesh/subgroup و پچ‌های cube/bindless؛ بدون VBO alias و shuffle |
| `gen8-no-vbo` | همهٔ پچ‌های WinNative به‌جز VBO alias، به‌همراه shuffle |
| `gen8-no-shuffle` | همهٔ پچ‌های WinNative به‌جز shuffle |
| `gen8-full` | کل stack فعلی شامل VBO alias و shuffle |
| `gen8-universal-plus` | `gen8-full` به‌همراه اصلاحات عمومی مدیریت حافظه/command stream، retained NIR serialization، descriptor layout mapping، A2 precision، descriptor heap آزمایشی و opt-in برای Concurrent Binning روی A840/KGSL |

این نام‌ها نتیجهٔ عملکرد را از پیش تعیین نمی‌کنند. آن‌ها فقط ترکیب patch-set را مشخص می‌کنند. variantی که از نظر کامپایل معتبر است الزاماً روی گوشی پایدار یا سریع‌تر نیست.

`gen8-universal-plus` variant پیش‌فرض workflow است. چند تغییر آن روی مسیرهای عمومی Turnip اثر دارند: بازیابی barrierهای زنجیرهٔ rendering، کاهش نگهداری NIR زنده در pipeline libraryها، آزادسازی BOهای بیش‌ازحد بزرگ command stream، مدیریت صحیح layoutهای descriptor و یک extension آزمایشی descriptor heap. `VK_EXT_descriptor_heap` به‌صورت پیش‌فرض تبلیغ نمی‌شود و تنها با `TU_EXPERIMENTAL=descriptor_heap` فعال خواهد شد.

یک آزمایش performance اختیاری نیز اضافه شده است: `TU_A840_CONCURRENT_BINNING=1` فقط روی شناسهٔ `0xffff44050A31` با KGSL، `allow_concurrent_binning` را فعال می‌کند. پیش‌فرض driver بدون تغییر محافظه‌کار باقی می‌ماند؛ این گزینه باید جداگانه با FPS، frametime، artifact و crash سنجیده شود و ممکن است روی برخی صحنه‌ها بدتر یا ناپایدار باشد. برای مقایسه، ابتدا بدون این متغیر و سپس با آن همان صحنه را اجرا کن.

## اجرای build

در GitHub:

1. مخزن را باز کن و به Actions برو.
2. workflow با نام **Build Turnip A840v2 (pinned Mesa, strict patches)** را انتخاب کن.
3. Run workflow را بزن و فقط یک variant انتخاب کن.
4. پس از پایان، artifact با نام شامل variant، commit Mesa و run number را دریافت کن.

Workflow فقط با `workflow_dispatch` اجرا می‌شود؛ روی هر push یا release خودکار اجرا نمی‌شود و چیزی را به `main` push یا منتشر نمی‌کند.

NDK r29 با SHA-1 رسمی `87e2bb7e9be5d6a1c6cdf5ec40dd4e0c6d07c30b` کنترل می‌شود. این نسخه برای حفظ قابلیت بازتولید زنجیرهٔ قبلی pin شده است؛ جدیدترین LTS رسمی در زمان بازبینی NDK r30 است و r29 در فهرست نسخه‌های قدیمی قرار دارد. r29 عمداً برای این مرحله حفظ شده تا compiler و patch-set هم‌زمان تغییر نکنند. پس از تأیید build و آزمون دستگاه، ارتقا به r30 باید در یک شاخه و آزمایش مستقل انجام شود.

## معیار پذیرش

artifact فقط وقتی «قابل اتکا» تلقی می‌شود که علاوه بر build و کنترل ELF/ZIP، در Peanuts Native و GameHub روی دستگاه واقعی آزمون شود. workflow نمی‌تواند به‌جای آزمون Ori و دیگر بازی‌ها روی OnePlus 15 تصمیم بگیرد.

تا پیش از ثبت تست دستگاه، manifest هر artifact مقدار `device_tested: false` دارد. افزایش FPS یا پایداری از پیش تضمین نشده است.
