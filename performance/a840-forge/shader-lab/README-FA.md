# A840 Shader Laboratory

این بسته، مجموعهٔ کنترل‌شدهٔ شیدرهای SPIR-V برای تحلیل کامپایلر و رفتار Adreno 840 است. شیدرها با Rust-GPU نسخهٔ ثابت v0.11.0 و Rust nightly ثابت کامپایل می‌شوند؛ هیچ وابستگی‌ای به Mojo یا کتابخانهٔ غیررسمی Adreno ندارد.

## شیدرها

| Entry point | هدف آزمایش |
| --- | --- |
| affine_lsr_probe | ضرب‌های صحیح affine، strength reduction و loop unrolling |
| divergent_loop_probe | واگرایی شاخه، زمان‌بندی ALU و هزینهٔ بازکردن حلقه |
| memory_stride_probe | locality و دسترسی strided به SSBO |
| shared_reduce_probe | shared memory، barrier و ترتیب work-item |

همهٔ کرنل‌ها Workgroup برابر ۶۴ دارند. هر ورودی/خروجی از طریق Storage Buffer منتقل می‌شود. امضای descriptor و ترتیب binding در کد مشخص است.

## ساخت و اعتبارسنجی

ساخت در GitHub Actions و به‌صورت مستقل از ساخت درایور اجرا می‌شود:

    cd performance/a840-forge/shader-lab
    cargo gpu install --shader-crate . --auto-install-rust-toolchain
    cargo gpu build --shader-crate . --target spirv-unknown-vulkan1.3 \
      --output-dir ./target/a840-spv --multimodule \
      --spirv-metadata name-variables --deny-warnings

هر فایل SPIR-V باید با spirv-val --target-env vulkan1.3 اعتبارسنجی شود. artifact این workflow فقط شیدرهای قابل‌اعتبارسنجی است؛ هنوز یک APK یا اجرای واقعی روی Adreno تولید نمی‌کند.

## قواعد نتیجه‌گیری

این آزمایش‌ها workloadهای مصنوعی‌اند و برای جداکردن رفتارهای مشخص GPU طراحی شده‌اند. هیچ‌کدام به‌تنهایی معادل workload بازی نیستند. زمان GPU باید در آینده با runner Vulkan روی خود OnePlus 15 گرفته شود و سپس با Peanuts/بازی در آزمون A/B تأیید شود. صرف کامپایل موفق SPIR-V یا سرعت بیشتر در microbenchmark، ادعای افزایش FPS بازی محسوب نمی‌شود.


## Static Shader Genome

پس از اعتبارسنجی SPIR-V، اسکریپت `performance/a840-forge/spirv_profile.py` تعداد دستورها، گروه‌های عملیات، basic blockها، loopها، branchها، barrierها، descriptorها و LocalSize را استخراج می‌کند. این داده‌ها برای ساخت آزمایش‌های هدفمند و مدل هزینهٔ اولیه مفیدند، اما تعداد opcode در SPIR-V با ISA واقعی IR3 یا زمان GPU برابر نیست. گزارش با برچسب `static_spirv_analysis_only` ذخیره می‌شود تا هیچ‌گاه به‌اشتباه به‌عنوان benchmark سخت‌افزاری استفاده نشود.
