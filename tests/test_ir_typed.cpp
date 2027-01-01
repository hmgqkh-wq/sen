#include "test_support.hpp"
#include "rift/ir/passes.hpp"
#include <bit>
#include <cstdint>
#include <random>
#include <unordered_map>
#include <vector>
namespace {
using namespace rift::ir;
std::vector<std::uint32_t> run(const Function& f,const std::vector<std::uint32_t>& args) {
 std::unordered_map<ValueId,std::uint32_t> values;
 for(const Instruction& i:f.instructions) {
  const auto get=[&values](ValueId id){return values.at(id);};std::uint32_t v=0U;
  switch(i.opcode) {
  case Opcode::parameter_u32:case Opcode::parameter_bool:v=args.at(i.immediate);break;
  case Opcode::parameter_f32:v=args.at(i.immediate);break;
  case Opcode::constant_u32:case Opcode::constant_bool:v=i.immediate;break;
  case Opcode::constant_f32:v=i.immediate;break;
  case Opcode::add_u32:v=get(i.src0)+get(i.src1);break;
  case Opcode::subtract_u32:v=get(i.src0)-get(i.src1);break;
  case Opcode::multiply_u32:v=get(i.src0)*get(i.src1);break;
  case Opcode::xor_u32:v=get(i.src0)^get(i.src1);break;
  case Opcode::and_u32:v=get(i.src0)&get(i.src1);break;
  case Opcode::or_u32:v=get(i.src0)|get(i.src1);break;
  case Opcode::dot_u8x4_unsigned:case Opcode::dot_u8x4_unsigned_scalar:{
   const std::uint32_t a=get(i.src0),b=get(i.src1);
   v=(a&0xffU)*(b&0xffU)+
     ((a>>8U)&0xffU)*((b>>8U)&0xffU)+
     ((a>>16U)&0xffU)*((b>>16U)&0xffU)+
     ((a>>24U)&0xffU)*((b>>24U)&0xffU);
   break;
  }
  case Opcode::equal_u32:v=get(i.src0)==get(i.src1)?1U:0U;break;
  case Opcode::unsigned_less_than_u32:v=get(i.src0)<get(i.src1)?1U:0U;break;
  case Opcode::logical_not:v=get(i.src0)==0U?1U:0U;break;
  case Opcode::logical_and:v=(get(i.src0)!=0U&&get(i.src1)!=0U)?1U:0U;break;
  case Opcode::logical_or:v=(get(i.src0)!=0U||get(i.src1)!=0U)?1U:0U;break;
  case Opcode::select_u32:v=get(i.src0)!=0U?get(i.src1):get(i.src2);break;
  case Opcode::add_f32:v=std::bit_cast<std::uint32_t>(std::bit_cast<float>(get(i.src0))+std::bit_cast<float>(get(i.src1)));break;
  case Opcode::subtract_f32:v=std::bit_cast<std::uint32_t>(std::bit_cast<float>(get(i.src0))-std::bit_cast<float>(get(i.src1)));break;
  case Opcode::multiply_f32:v=std::bit_cast<std::uint32_t>(std::bit_cast<float>(get(i.src0))*std::bit_cast<float>(get(i.src1)));break;
  case Opcode::negate_f32:v=std::bit_cast<std::uint32_t>(-std::bit_cast<float>(get(i.src0)));break;
  }
  values.emplace(i.result,v);
 }
 std::vector<std::uint32_t> out;for(ValueId id:f.return_values)out.push_back(values.at(id));return out;
}
bool optimize_ok(Function& f,OptimizationStats& s) {
 std::vector<Diagnostic> d;return optimize(f,s,d)&&d.empty();
}
}
RIFT_TEST(test_typed_ir_valid_parameters_and_select) {
 Function f{"typed",{{1U,Opcode::parameter_u32,kInvalidValue,kInvalidValue,0U},
 {2U,Opcode::parameter_u32,kInvalidValue,kInvalidValue,1U},{3U,Opcode::equal_u32,1U,2U,0U},
 {4U,Opcode::select_u32,3U,1U,0U,2U}},{4U},{ValueType::u32,ValueType::u32}};
 RIFT_CHECK(verify(f).empty());
}
RIFT_TEST(test_typed_ir_rejects_mismatch_and_bad_bool) {
 Function a{"mismatch",{{1U,Opcode::parameter_bool,kInvalidValue,kInvalidValue,0U},
 {2U,Opcode::parameter_u32,kInvalidValue,kInvalidValue,1U},{3U,Opcode::add_u32,1U,2U,0U}},
 {3U},{ValueType::boolean,ValueType::u32}};
 RIFT_CHECK(!verify(a).empty());
 Function b{"bad_bool",{{1U,Opcode::constant_bool,kInvalidValue,kInvalidValue,2U}},{1U},{}};
 RIFT_CHECK(!verify(b).empty());
 Function c{"bad_sig",{{1U,Opcode::parameter_bool,kInvalidValue,kInvalidValue,0U}},{1U},{ValueType::u32}};
 RIFT_CHECK(!verify(c).empty());
}
RIFT_TEST(test_optimizer_cse_and_randomized_equivalence) {
 Function f{"cse",{{1U,Opcode::parameter_u32,kInvalidValue,kInvalidValue,0U},
 {2U,Opcode::parameter_u32,kInvalidValue,kInvalidValue,1U},{3U,Opcode::add_u32,1U,2U,0U},
 {4U,Opcode::add_u32,2U,1U,0U},{5U,Opcode::multiply_u32,4U,1U,0U}},
 {3U,4U,5U},{ValueType::u32,ValueType::u32}};
 const Function original=f;OptimizationStats stats;RIFT_CHECK(optimize_ok(f,stats));
 RIFT_CHECK(stats.common_subexpressions>=1U);RIFT_CHECK(f.return_values[0]==f.return_values[1]);
 std::mt19937_64 rng(0xA840U);
 for(std::size_t n=0;n<10000U;++n) {
  std::vector<std::uint32_t> args{static_cast<std::uint32_t>(rng()),static_cast<std::uint32_t>(rng())};
  RIFT_CHECK(run(original,args)==run(f,args));
 }
}
RIFT_TEST(test_optimizer_identities_and_randomized_equivalence) {
 Function f{"ident",{{1U,Opcode::parameter_u32,kInvalidValue,kInvalidValue,0U},
 {2U,Opcode::constant_u32,kInvalidValue,kInvalidValue,0U},
 {3U,Opcode::constant_u32,kInvalidValue,kInvalidValue,1U},{4U,Opcode::add_u32,1U,2U,0U},
 {5U,Opcode::multiply_u32,1U,2U,0U},{6U,Opcode::multiply_u32,1U,3U,0U},
 {7U,Opcode::xor_u32,1U,1U,0U},{8U,Opcode::or_u32,2U,1U,0U},
 {10U,Opcode::constant_u32,kInvalidValue,kInvalidValue,UINT32_MAX},
 {9U,Opcode::and_u32,1U,10U,0U}},{4U,5U,6U,7U,8U,9U},{ValueType::u32}};
 const Function original=f;OptimizationStats stats;RIFT_CHECK(optimize_ok(f,stats));
 RIFT_CHECK(stats.simplified_instructions>=5U);std::mt19937_64 rng(0x51A7U);
 for(std::size_t n=0;n<10000U;++n) {
  std::vector<std::uint32_t> args{static_cast<std::uint32_t>(rng())};
  RIFT_CHECK(run(original,args)==run(f,args));
 }
}
RIFT_TEST(test_optimizer_folds_boolean_and_select) {
 Function f{"boolfold",{{1U,Opcode::constant_u32,kInvalidValue,kInvalidValue,5U},
 {2U,Opcode::constant_u32,kInvalidValue,kInvalidValue,5U},{3U,Opcode::equal_u32,1U,2U,0U},
 {4U,Opcode::constant_u32,kInvalidValue,kInvalidValue,99U},{5U,Opcode::select_u32,3U,4U,0U,1U}},
 {3U,5U},{}};
 OptimizationStats stats;RIFT_CHECK(optimize_ok(f,stats));RIFT_CHECK(f.instructions.size()==2U);
 RIFT_CHECK(f.instructions[0].opcode==Opcode::constant_bool&&f.instructions[0].immediate==1U);
 RIFT_CHECK(f.instructions[1].immediate==99U);
}
RIFT_TEST(test_bool_parameter_zero_one_semantics) {
 Function f{"boolarg",{{1U,Opcode::parameter_bool,kInvalidValue,kInvalidValue,0U},
 {2U,Opcode::logical_not,1U,kInvalidValue,0U}},{2U},{ValueType::boolean}};
 RIFT_CHECK(verify(f).empty());RIFT_CHECK(run(f,{0U})[0]==1U);RIFT_CHECK(run(f,{1U})[0]==0U);
}

RIFT_TEST(test_typed_ir_scalar_u8x4_dot_evaluates_and_optimizes) {
 Function f{"scalar_dot",
  {{1U,Opcode::parameter_u32,kInvalidValue,kInvalidValue,0U},
   {2U,Opcode::constant_u32,kInvalidValue,kInvalidValue,0x04030201U},
   {3U,Opcode::dot_u8x4_unsigned_scalar,1U,2U,0U}},
  {3U},{ValueType::u32}};
 RIFT_CHECK(verify(f).empty());
 const Function original=f;
 RIFT_CHECK(run(original,{0x08070605U})[0]==70U);
 OptimizationStats stats;
 RIFT_CHECK(optimize_ok(f,stats));
 RIFT_CHECK(run(f,{0x08070605U})[0]==70U);
}
