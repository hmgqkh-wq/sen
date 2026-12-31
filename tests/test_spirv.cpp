#include "test_support.hpp"
#include "rift/spirv/module.hpp"
#include <cstdint>
#include <vector>

RIFT_TEST(test_spirv_rejects_empty_and_malformed_modules) {
 const std::vector<std::uint32_t> empty{};
 const auto empty_report=rift::spirv::validate_module(empty);
 RIFT_CHECK(!empty_report.valid);

 const std::vector<std::uint32_t> bad_magic{
  0U,0x00010600U,0U,1U,0U
 };
 const auto malformed_report=rift::spirv::validate_module(bad_magic);
 RIFT_CHECK(!malformed_report.valid);
 RIFT_CHECK(!malformed_report.diagnostics.empty());
}
