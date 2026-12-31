#include "test_support.hpp"
void test_ir_accepts_valid_ssa();
void test_ir_rejects_use_before_definition();
void test_ir_rejects_duplicate_definition();
void test_optimizer_folds_integer_expression();
void test_optimizer_uses_defined_unsigned_wraparound();
void test_optimizer_removes_dead_pure_instructions();
void test_spsc_ring_preserves_order_and_reports_drops();
void test_spsc_ring_concurrent_transfer();
void test_kgsl_errno_classification();
void test_host_probe_does_not_claim_android_access();
void test_typed_ir_valid_parameters_and_select();
void test_typed_ir_rejects_mismatch_and_bad_bool();
void test_optimizer_cse_and_randomized_equivalence();
void test_optimizer_identities_and_randomized_equivalence();
void test_optimizer_folds_boolean_and_select();
void test_bool_parameter_zero_one_semantics();
void test_spirv_rejects_empty_and_malformed_modules();
int main() {
 RIFT_RUN(test_ir_accepts_valid_ssa);
 RIFT_RUN(test_ir_rejects_use_before_definition);
 RIFT_RUN(test_ir_rejects_duplicate_definition);
 RIFT_RUN(test_optimizer_folds_integer_expression);
 RIFT_RUN(test_optimizer_uses_defined_unsigned_wraparound);
 RIFT_RUN(test_optimizer_removes_dead_pure_instructions);
 RIFT_RUN(test_spsc_ring_preserves_order_and_reports_drops);
 RIFT_RUN(test_spsc_ring_concurrent_transfer);
 RIFT_RUN(test_kgsl_errno_classification);
 RIFT_RUN(test_host_probe_does_not_claim_android_access);
 RIFT_RUN(test_typed_ir_valid_parameters_and_select);
 RIFT_RUN(test_typed_ir_rejects_mismatch_and_bad_bool);
 RIFT_RUN(test_optimizer_cse_and_randomized_equivalence);
 RIFT_RUN(test_optimizer_identities_and_randomized_equivalence);
 RIFT_RUN(test_optimizer_folds_boolean_and_select);
 RIFT_RUN(test_bool_parameter_zero_one_semantics);
 RIFT_RUN(test_spirv_rejects_empty_and_malformed_modules);
 std::cout<<"RIFT tests: "<<g_passed_tests<<" passed, "<<g_failed_tests<<" failed\\n";
 return g_failed_tests==0?EXIT_SUCCESS:EXIT_FAILURE;
}
