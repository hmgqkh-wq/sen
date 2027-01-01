#include "rift/ir/passes.hpp"
#include <algorithm>
#include <functional>
#include <limits>
#include <unordered_map>
#include <unordered_set>
namespace rift::ir {
namespace {
struct Constant {ValueType type;std::uint32_t bits;};
struct Key {
 Opcode op;ValueId a,b,c;std::uint32_t imm;
 bool operator==(const Key&) const noexcept=default;
};
struct KeyHash {
 std::size_t operator()(const Key& k) const noexcept {
  std::size_t h=static_cast<std::size_t>(k.op);
  const auto mix=[&h](std::uint64_t v){h^=std::hash<std::uint64_t>{}(v)+
   static_cast<std::size_t>(0x9e3779b9U)+(h<<6U)+(h>>2U);};
  mix(k.a);mix(k.b);mix(k.c);mix(k.imm);return h;
 }
};
bool u32bin(Opcode o) noexcept {
 return o==Opcode::add_u32||o==Opcode::subtract_u32||o==Opcode::multiply_u32||
        o==Opcode::xor_u32||o==Opcode::and_u32||o==Opcode::or_u32||
        o==Opcode::dot_u8x4_unsigned||o==Opcode::dot_u8x4_unsigned_scalar;
}
bool boolbin(Opcode o) noexcept {return o==Opcode::logical_and||o==Opcode::logical_or;}
bool f32bin(Opcode o) noexcept {return o==Opcode::add_f32||o==Opcode::subtract_f32||o==Opcode::multiply_f32;}
bool cse_eligible(Opcode o) noexcept {return !f32bin(o)&&o!=Opcode::negate_f32;}
bool commutative(Opcode o) noexcept {
 return o==Opcode::add_u32||o==Opcode::multiply_u32||o==Opcode::xor_u32||
        o==Opcode::and_u32||o==Opcode::or_u32||o==Opcode::dot_u8x4_unsigned||
        o==Opcode::dot_u8x4_unsigned_scalar||
        o==Opcode::equal_u32||
        o==Opcode::logical_and||o==Opcode::logical_or;
}
bool use0(Opcode o) noexcept {
 return o!=Opcode::parameter_u32&&o!=Opcode::parameter_bool&&
        o!=Opcode::parameter_f32&&o!=Opcode::constant_u32&&
        o!=Opcode::constant_bool&&o!=Opcode::constant_f32;
}
bool use1(Opcode o) noexcept {
 return u32bin(o)||boolbin(o)||f32bin(o)||o==Opcode::equal_u32||
        o==Opcode::unsigned_less_than_u32||o==Opcode::select_u32;
}
bool use2(Opcode o) noexcept{return o==Opcode::select_u32;}
bool known(Opcode o) noexcept {
 switch(o) {
 case Opcode::parameter_u32:case Opcode::parameter_bool:
 case Opcode::constant_u32:case Opcode::constant_bool:
 case Opcode::add_u32:case Opcode::subtract_u32:case Opcode::multiply_u32:
 case Opcode::xor_u32:case Opcode::and_u32:case Opcode::or_u32:
 case Opcode::dot_u8x4_unsigned:case Opcode::dot_u8x4_unsigned_scalar:
 case Opcode::equal_u32:case Opcode::unsigned_less_than_u32:
 case Opcode::logical_not:case Opcode::logical_and:case Opcode::logical_or:
 case Opcode::select_u32:case Opcode::parameter_f32:
 case Opcode::constant_f32:case Opcode::add_f32:case Opcode::subtract_f32:
 case Opcode::multiply_f32:case Opcode::negate_f32:return true;
 }
 return false;
}
ValueId resolve(ValueId id,const std::unordered_map<ValueId,ValueId>& aliases) {
 ValueId v=id;
 for(std::size_t n=0;n<=aliases.size();++n) {
  const auto it=aliases.find(v);if(it==aliases.end())return v;v=it->second;
 }
 return id;
}
Key make_key(const Instruction& i) noexcept {
 Key k{i.opcode,i.src0,i.src1,i.src2,i.immediate};
 if(commutative(k.op)&&k.b<k.a)std::swap(k.a,k.b);
 return k;
}
bool eval(const Instruction& i,const std::unordered_map<ValueId,Constant>& cs,Constant& out) {
 if(i.opcode==Opcode::constant_u32){out={ValueType::u32,i.immediate};return true;}
 if(i.opcode==Opcode::constant_bool){out={ValueType::boolean,i.immediate};return true;}
 if(i.opcode==Opcode::constant_f32){out={ValueType::f32,i.immediate};return true;}
 const auto get=[&cs](ValueId id)->const Constant*{auto it=cs.find(id);return it==cs.end()?nullptr:&it->second;};
 const Constant* a=use0(i.opcode)?get(i.src0):nullptr;
 const Constant* b=use1(i.opcode)?get(i.src1):nullptr;
 const Constant* c=use2(i.opcode)?get(i.src2):nullptr;
 if((use0(i.opcode)&&!a)||(use1(i.opcode)&&!b)||(use2(i.opcode)&&!c))return false;
 switch(i.opcode) {
 case Opcode::add_u32:out={ValueType::u32,a->bits+b->bits};return true;
 case Opcode::subtract_u32:out={ValueType::u32,a->bits-b->bits};return true;
 case Opcode::multiply_u32:out={ValueType::u32,a->bits*b->bits};return true;
 case Opcode::xor_u32:out={ValueType::u32,a->bits^b->bits};return true;
 case Opcode::and_u32:out={ValueType::u32,a->bits&b->bits};return true;
 case Opcode::or_u32:out={ValueType::u32,a->bits|b->bits};return true;
 case Opcode::dot_u8x4_unsigned:case Opcode::dot_u8x4_unsigned_scalar:{
  const std::uint32_t x0=(a->bits&0xffU)*(b->bits&0xffU);
  const std::uint32_t x1=((a->bits>>8U)&0xffU)*((b->bits>>8U)&0xffU);
  const std::uint32_t x2=((a->bits>>16U)&0xffU)*((b->bits>>16U)&0xffU);
  const std::uint32_t x3=((a->bits>>24U)&0xffU)*((b->bits>>24U)&0xffU);
  out={ValueType::u32,x0+x1+x2+x3};return true;
 }
 case Opcode::equal_u32:out={ValueType::boolean,a->bits==b->bits?1U:0U};return true;
 case Opcode::unsigned_less_than_u32:out={ValueType::boolean,a->bits<b->bits?1U:0U};return true;
 case Opcode::logical_not:out={ValueType::boolean,a->bits==0U?1U:0U};return true;
 case Opcode::logical_and:out={ValueType::boolean,(a->bits!=0U&&b->bits!=0U)?1U:0U};return true;
 case Opcode::logical_or:out={ValueType::boolean,(a->bits!=0U||b->bits!=0U)?1U:0U};return true;
 case Opcode::select_u32:out={ValueType::u32,a->bits?b->bits:c->bits};return true;
 case Opcode::add_f32:case Opcode::subtract_f32:case Opcode::multiply_f32:case Opcode::negate_f32:return false;
 case Opcode::parameter_u32:case Opcode::parameter_bool:case Opcode::parameter_f32:
 case Opcode::constant_u32:case Opcode::constant_bool:case Opcode::constant_f32:break;
 }
 return false;
}
bool simplify(const Instruction& i,const std::unordered_map<ValueId,Constant>& cs,
              ValueId& alias,Constant& constant,bool& is_constant) {
 const auto get=[&cs](ValueId id)->const Constant*{auto it=cs.find(id);return it==cs.end()?nullptr:&it->second;};
 const Constant* a=use0(i.opcode)?get(i.src0):nullptr;
 const Constant* b=use1(i.opcode)?get(i.src1):nullptr;
 const Constant* c=use2(i.opcode)?get(i.src2):nullptr;
 is_constant=false;
 const auto to_alias=[&alias](ValueId id){alias=id;return true;};
 const auto u32=[&](std::uint32_t v){constant={ValueType::u32,v};is_constant=true;return true;};
 const auto boolean=[&](bool v){constant={ValueType::boolean,v?1U:0U};is_constant=true;return true;};
 switch(i.opcode) {
 case Opcode::add_u32:if(b&&b->bits==0U)return to_alias(i.src0);if(a&&a->bits==0U)return to_alias(i.src1);break;
 case Opcode::subtract_u32:if(b&&b->bits==0U)return to_alias(i.src0);if(i.src0==i.src1)return u32(0U);break;
 case Opcode::multiply_u32:
  if((a&&a->bits==0U)||(b&&b->bits==0U))return u32(0U);
  if(b&&b->bits==1U)return to_alias(i.src0);if(a&&a->bits==1U)return to_alias(i.src1);break;
 case Opcode::xor_u32:
  if(i.src0==i.src1)return u32(0U);if(b&&b->bits==0U)return to_alias(i.src0);
  if(a&&a->bits==0U)return to_alias(i.src1);break;
 case Opcode::and_u32:
  if((a&&a->bits==0U)||(b&&b->bits==0U))return u32(0U);
  if(b&&b->bits==UINT32_MAX)return to_alias(i.src0);
  if(a&&a->bits==UINT32_MAX)return to_alias(i.src1);
  if(i.src0==i.src1)return to_alias(i.src0);break;
 case Opcode::or_u32:
  if(b&&b->bits==0U)return to_alias(i.src0);if(a&&a->bits==0U)return to_alias(i.src1);
  if((a&&a->bits==UINT32_MAX)||(b&&b->bits==UINT32_MAX))return u32(UINT32_MAX);
  if(i.src0==i.src1)return to_alias(i.src0);break;
 case Opcode::dot_u8x4_unsigned:case Opcode::dot_u8x4_unsigned_scalar:break;
 case Opcode::equal_u32:if(i.src0==i.src1)return boolean(true);break;
 case Opcode::unsigned_less_than_u32:if(i.src0==i.src1)return boolean(false);break;
 case Opcode::logical_and:
  if(a)return a->bits==0U?boolean(false):to_alias(i.src1);
  if(b)return b->bits==0U?boolean(false):to_alias(i.src0);
  if(i.src0==i.src1)return to_alias(i.src0);break;
 case Opcode::logical_or:
  if(a)return a->bits!=0U?boolean(true):to_alias(i.src1);
  if(b)return b->bits!=0U?boolean(true):to_alias(i.src0);
  if(i.src0==i.src1)return to_alias(i.src0);break;
 case Opcode::select_u32:
  if(i.src1==i.src2)return to_alias(i.src1);
  if(a)return to_alias(a->bits?i.src1:i.src2);
  if(b&&c&&b->bits==c->bits)return to_alias(i.src1);break;
 case Opcode::parameter_u32:case Opcode::parameter_bool:case Opcode::parameter_f32:
 case Opcode::constant_u32:case Opcode::constant_bool:case Opcode::constant_f32:
 case Opcode::logical_not:case Opcode::add_f32:case Opcode::subtract_f32:
 case Opcode::multiply_f32:case Opcode::negate_f32:break;
 }
 return false;
}
void set_constant(Instruction& i,Constant c) noexcept {
 i.opcode=c.type==ValueType::u32?Opcode::constant_u32:
           c.type==ValueType::boolean?Opcode::constant_bool:Opcode::constant_f32;
 i.src0=kInvalidValue;i.src1=kInvalidValue;i.src2=kInvalidValue;i.immediate=c.bits;
}
void rewrite(Function& f,OptimizationStats& s) {
 std::unordered_map<ValueId,ValueId> aliases;
 std::unordered_map<ValueId,Constant> constants;
 std::unordered_map<Key,ValueId,KeyHash> available;
 std::vector<Instruction> out;
 aliases.reserve(f.instructions.size());constants.reserve(f.instructions.size());
 available.reserve(f.instructions.size());out.reserve(f.instructions.size());
 for(Instruction i:f.instructions) {
  if(use0(i.opcode))i.src0=resolve(i.src0,aliases);
  if(use1(i.opcode))i.src1=resolve(i.src1,aliases);
  if(use2(i.opcode))i.src2=resolve(i.src2,aliases);
  Constant value{};
  if(i.opcode!=Opcode::constant_u32&&i.opcode!=Opcode::constant_bool&&
     i.opcode!=Opcode::constant_f32&&eval(i,constants,value)) {
   set_constant(i,value);++s.folded_instructions;
  } else {
   ValueId replacement=kInvalidValue;Constant c{};bool is_constant=false;
   if(simplify(i,constants,replacement,c,is_constant)) {
    if(is_constant){set_constant(i,c);++s.simplified_instructions;}
    else {aliases.insert_or_assign(i.result,resolve(replacement,aliases));++s.simplified_instructions;continue;}
   }
  }
  const Key k=make_key(i);
  if(cse_eligible(i.opcode)) {
   auto found=available.find(k);
   if(found!=available.end()){aliases.insert_or_assign(i.result,resolve(found->second,aliases));++s.common_subexpressions;continue;}
   available.emplace(k,i.result);
  }
  out.push_back(i);
  if(i.opcode==Opcode::constant_u32)constants.insert_or_assign(i.result,Constant{ValueType::u32,i.immediate});
  else if(i.opcode==Opcode::constant_bool)constants.insert_or_assign(i.result,Constant{ValueType::boolean,i.immediate});
  else if(i.opcode==Opcode::constant_f32)constants.insert_or_assign(i.result,Constant{ValueType::f32,i.immediate});
 }
 for(ValueId& id:f.return_values)id=resolve(id,aliases);
 f.instructions=std::move(out);
}
void dce(Function& f,OptimizationStats& s) {
 std::unordered_set<ValueId> live;
 live.reserve(f.instructions.size()+f.return_values.size());
 for(ValueId id:f.return_values)live.insert(id);
 std::vector<Instruction> out;out.reserve(f.instructions.size());
 for(auto it=f.instructions.rbegin();it!=f.instructions.rend();++it) {
  const Instruction& i=*it;
  if(!live.contains(i.result)){++s.removed_instructions;continue;}
  out.push_back(i);
  if(use0(i.opcode))live.insert(i.src0);
  if(use1(i.opcode))live.insert(i.src1);
  if(use2(i.opcode))live.insert(i.src2);
 }
 std::reverse(out.begin(),out.end());f.instructions=std::move(out);
}
} // namespace

std::vector<Diagnostic> verify(const Function& f) {
 std::vector<Diagnostic> d;std::unordered_map<ValueId,ValueType> defined;
 defined.reserve(f.instructions.size());
 for(std::size_t n=0;n<f.instructions.size();++n) {
  const Instruction& i=f.instructions[n];
  if(i.result==kInvalidValue){d.push_back({n,"invalid result id"});continue;}
  if(defined.contains(i.result)){d.push_back({n,"SSA result redefined"});continue;}
  if(!known(i.opcode)){d.push_back({n,"unknown opcode"});continue;}
  const auto operand=[&](ValueId id,ValueType type,const char* name) {
   if(id==kInvalidValue){d.push_back({n,std::string(name)+" invalid"});return;}
   auto it=defined.find(id);
   if(it==defined.end()){d.push_back({n,std::string(name)+" undefined or used before definition"});return;}
   if(it->second!=type)d.push_back({n,std::string(name)+" wrong type"});
  };
  const auto unused=[&](ValueId id,const char* name){if(id!=kInvalidValue)d.push_back({n,std::string(name)+" must be unused"});};
  ValueType result=ValueType::u32;
  switch(i.opcode) {
  case Opcode::parameter_u32:case Opcode::parameter_bool:case Opcode::parameter_f32:{
   unused(i.src0,"src0");unused(i.src1,"src1");unused(i.src2,"src2");
   const auto p=static_cast<std::size_t>(i.immediate);
   result=i.opcode==Opcode::parameter_u32?ValueType::u32:
          i.opcode==Opcode::parameter_bool?ValueType::boolean:ValueType::f32;
   if(p>=f.parameters.size())d.push_back({n,"parameter index out of range"});
   else if(f.parameters[p]!=result)d.push_back({n,"parameter type mismatch"});
   break;}
  case Opcode::constant_u32:case Opcode::constant_f32:
   unused(i.src0,"src0");unused(i.src1,"src1");unused(i.src2,"src2");
   if(i.opcode==Opcode::constant_f32)result=ValueType::f32;
   break;
  case Opcode::constant_bool:
   unused(i.src0,"src0");unused(i.src1,"src1");unused(i.src2,"src2");
   if(i.immediate>1U)d.push_back({n,"bool constant must be 0 or 1"});
   result=ValueType::boolean;break;
  case Opcode::add_u32:case Opcode::subtract_u32:case Opcode::multiply_u32:
  case Opcode::xor_u32:case Opcode::and_u32:case Opcode::or_u32:
  case Opcode::dot_u8x4_unsigned:case Opcode::dot_u8x4_unsigned_scalar:
   operand(i.src0,ValueType::u32,"src0");operand(i.src1,ValueType::u32,"src1");unused(i.src2,"src2");break;
  case Opcode::equal_u32:case Opcode::unsigned_less_than_u32:
   operand(i.src0,ValueType::u32,"src0");operand(i.src1,ValueType::u32,"src1");
   unused(i.src2,"src2");result=ValueType::boolean;break;
  case Opcode::logical_not:
   operand(i.src0,ValueType::boolean,"src0");unused(i.src1,"src1");unused(i.src2,"src2");
   result=ValueType::boolean;break;
  case Opcode::add_f32:case Opcode::subtract_f32:case Opcode::multiply_f32:
   operand(i.src0,ValueType::f32,"src0");operand(i.src1,ValueType::f32,"src1");
   unused(i.src2,"src2");result=ValueType::f32;break;
  case Opcode::negate_f32:
   operand(i.src0,ValueType::f32,"src0");unused(i.src1,"src1");
   unused(i.src2,"src2");result=ValueType::f32;break;
  case Opcode::logical_and:case Opcode::logical_or:
   operand(i.src0,ValueType::boolean,"src0");operand(i.src1,ValueType::boolean,"src1");
   unused(i.src2,"src2");result=ValueType::boolean;break;
  case Opcode::select_u32:
   operand(i.src0,ValueType::boolean,"condition");operand(i.src1,ValueType::u32,"true value");
   operand(i.src2,ValueType::u32,"false value");break;
  }
  const bool imm=i.opcode==Opcode::parameter_u32||i.opcode==Opcode::parameter_bool||
                 i.opcode==Opcode::parameter_f32||i.opcode==Opcode::constant_u32||
                 i.opcode==Opcode::constant_bool||i.opcode==Opcode::constant_f32;
  if(!imm&&i.immediate!=0U)d.push_back({n,"unexpected immediate"});
  defined.emplace(i.result,result);
 }
 for(ValueId id:f.return_values)if(!defined.contains(id))d.push_back({f.instructions.size(),"undefined return value"});
 return d;
}
bool optimize(Function& f,OptimizationStats& stats,std::vector<Diagnostic>& diagnostics) {
 stats={};diagnostics=verify(f);if(!diagnostics.empty())return false;
 rewrite(f,stats);dce(f,stats);diagnostics=verify(f);return diagnostics.empty();
}
} // namespace rift::ir
