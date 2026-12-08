// Copyright 2021 The Lynx Authors. All rights reserved.
// Licensed under the Apache License Version 2.0 that can be found in the
// LICENSE file in the root directory of this source tree.

#include "glsl/glsl_ast_printer.h"

#include <array>

namespace wgx {
namespace glsl {

namespace {

// WGSL vector comparisons are component-wise. GLSL expresses those operations
// with built-ins such as lessThan(), which return a bvec of the same width.
const char* GetVectorComparisonBuiltin(ast::BinaryOp op) {
  switch (op) {
    case ast::BinaryOp::kEqual:
      return "equal";
    case ast::BinaryOp::kNotEqual:
      return "notEqual";
    case ast::BinaryOp::kLessThan:
      return "lessThan";
    case ast::BinaryOp::kGreaterThan:
      return "greaterThan";
    case ast::BinaryOp::kLessThanEqual:
      return "lessThanEqual";
    case ast::BinaryOp::kGreaterThanEqual:
      return "greaterThanEqual";
    default:
      return nullptr;
  }
}

}  // namespace

static std::string skip_glsl_keywords(const std::string_view& name) {
  if (name == "out" || name == "in" || name == "main" || name == "input" ||
      name == "output") {
    std::string ret{name.begin(), name.end()};
    ret += "_1";
    return ret;
  } else {
    return std::string{name.begin(), name.end()};
  }
}

std::string AstPrinter::GetOutputName(std::string_view name) const {
  return skip_glsl_keywords(name);
}

std::string AstPrinter::GetOutputName(const semantic::Symbol* symbol,
                                      std::string_view fallback_name) const {
#ifdef WGX_OUTPUT_ORIGINAL_NAME
  return GetOutputName(fallback_name);
#else

  if (symbol == nullptr) {
    return GetOutputName(fallback_name);
  }

  if (symbol->kind == semantic::SymbolKind::kBuiltinType ||
      symbol->kind == semantic::SymbolKind::kBuiltinFunction ||
      symbol->kind == semantic::SymbolKind::kStructMember) {
    return GetOutputName(symbol->original_name.empty() ? fallback_name
                                                       : symbol->original_name);
  }

  auto it = symbol_names_.find(symbol);
  if (it != symbol_names_.end()) {
    return it->second;
  }

  std::string symbol_name = "wgx_symbol_";
  symbol_name += std::to_string(symbol->id);

  auto [inserted_it, _] = symbol_names_.emplace(symbol, symbol_name);
  return inserted_it->second;

#endif
}

std::string AstPrinter::GetInterfaceVariableName(
    const ast::Identifier* identifier, ast::Attribute* location_attr,
    bool input) const {
  const auto stage = func_->GetFunction()->GetPipelineStage();
  const bool is_stage_varying =
      (stage == ast::PipelineStage::kVertex && !input) ||
      (stage == ast::PipelineStage::kFragment && input);
  if (is_stage_varying && location_attr != nullptr &&
      location_attr->GetType() == ast::AttributeType::kLocation) {
    auto* location = static_cast<ast::LocationAttribute*>(location_attr);
    return "wgx_varying_" + std::to_string(location->index);
  }

  std::string name = input ? "wgx_in_" : "wgx_out_";
  if (identifier == nullptr) {
    return name + "unnamed";
  }
  const auto* symbol = FindDeclSymbol(identifier);
  if (symbol != nullptr) {
    name += std::to_string(symbol->id);
    return name;
  }
  name += skip_glsl_keywords(identifier->name);
  return name;
}

const semantic::Symbol* AstPrinter::FindSymbol(
    const ast::IdentifierExp* identifier) const {
  if (identifier == nullptr) {
    return nullptr;
  }

  auto it = ident_symbols_.find(identifier);
  return it == ident_symbols_.end() ? nullptr : it->second;
}

const semantic::Symbol* AstPrinter::FindSymbol(
    const ast::Identifier* identifier) const {
  if (identifier == nullptr) {
    return nullptr;
  }

  if (!identifier_symbols_built_) {
    for (const auto& [ident_exp, symbol] : ident_symbols_) {
      if (ident_exp != nullptr && ident_exp->ident != nullptr &&
          symbol != nullptr) {
        identifier_symbols_.emplace(ident_exp->ident, symbol);
      }
    }
    identifier_symbols_built_ = true;
  }

  auto it = identifier_symbols_.find(identifier);
  return it == identifier_symbols_.end() ? nullptr : it->second;
}

const semantic::Symbol* AstPrinter::FindDeclSymbol(
    const ast::Identifier* declaration) const {
  auto it = declaration_symbols_.find(declaration);
  return it == declaration_symbols_.end() ? nullptr : it->second;
}

AstPrinter::LocallyKnownVectorType AstPrinter::TryGetLocallyKnownVectorType(
    const ast::Type& type) const {
  if (type.expr == nullptr || type.expr->ident == nullptr) {
    return {};
  }

  const auto& name = type.expr->ident->name;
  size_t width = 0;
  if (name == "vec2") {
    width = 2;
  } else if (name == "vec3") {
    width = 3;
  } else if (name == "vec4") {
    width = 4;
  } else {
    return {};
  }

  const auto& args = type.expr->ident->args;
  if (args.size() != 1 ||
      args[0]->GetType() != ast::ExpressionType::kIdentifier) {
    return {};
  }

  const auto* component = static_cast<const ast::IdentifierExp*>(args[0]);
  if (component->ident == nullptr) {
    return {};
  }

  const auto& component_name = component->ident->name;
  if (component_name == "f32") {
    return {"vec" + std::to_string(width), width};
  }
  if (component_name == "i32") {
    return {"ivec" + std::to_string(width), width};
  }
  if (component_name == "u32") {
    return {"uvec" + std::to_string(width), width};
  }
  if (component_name == "bool") {
    return {"bvec" + std::to_string(width), width};
  }
  return {};
}

AstPrinter::LocallyKnownVectorType AstPrinter::TryGetLocallyKnownVectorType(
    ast::Expression* expression) const {
  if (expression == nullptr) {
    return {};
  }

  switch (expression->GetType()) {
    case ast::ExpressionType::kIdentifier: {
      auto* identifier = static_cast<ast::IdentifierExp*>(expression);
      const auto* symbol = FindSymbol(identifier);
      if (symbol == nullptr || symbol->declaration == nullptr) {
        return {};
      }
      switch (symbol->kind) {
        case semantic::SymbolKind::kVar:
        case semantic::SymbolKind::kLet:
        case semantic::SymbolKind::kConst:
        case semantic::SymbolKind::kParameter:
          return TryGetLocallyKnownVectorType(
              static_cast<const ast::Variable*>(symbol->declaration)->type);
        default:
          return {};
      }
    }
    case ast::ExpressionType::kFuncCall: {
      auto* call = static_cast<ast::FunctionCallExp*>(expression);
      return TryGetLocallyKnownVectorType(ast::Type{call->ident});
    }
    case ast::ExpressionType::kParenExp: {
      auto* paren = static_cast<ast::ParenExp*>(expression);
      return paren->exps.size() == 1
                 ? TryGetLocallyKnownVectorType(paren->exps[0])
                 : LocallyKnownVectorType{};
    }
    case ast::ExpressionType::kUnaryExp: {
      auto* unary = static_cast<ast::UnaryExp*>(expression);
      switch (unary->op) {
        case ast::UnaryOp::kComplement:
        case ast::UnaryOp::kNegation:
        case ast::UnaryOp::kNot:
          return TryGetLocallyKnownVectorType(unary->exp);
        default:
          return {};
      }
    }
    case ast::ExpressionType::kBinaryExp: {
      auto* binary = static_cast<ast::BinaryExp*>(expression);
      if (GetVectorComparisonBuiltin(binary->op) == nullptr) {
        return {};
      }
      LocallyKnownVectorType operand_type =
          TryGetLocallyKnownVectorType(binary->lhs);
      if (!operand_type.IsValid()) {
        operand_type = TryGetLocallyKnownVectorType(binary->rhs);
      }
      return operand_type.IsValid()
                 ? LocallyKnownVectorType{"bvec" + std::to_string(
                                                       operand_type.width),
                                          operand_type.width}
                 : LocallyKnownVectorType{};
    }
    default:
      return {};
  }
}

void AstPrinter::RequireSelectType(const LocallyKnownVectorType& type) {
  for (const auto& required_type : required_select_types_) {
    if (required_type.glsl_name == type.glsl_name) {
      return;
    }
  }
  required_select_types_.push_back(type);
}

void AstPrinter::Visit(ast::Attribute* attribute) {
  switch (attribute->GetType()) {
    case ast::AttributeType::kLocation: {
      auto* location = static_cast<ast::LocationAttribute*>(attribute);
      ss_ << "layout(location =" << location->index << ") ";
    } break;
    case ast::AttributeType::kInterpolate: {
      auto* interpolate = static_cast<ast::InterpolateAttribute*>(attribute);

      if (interpolate->type == ast::InterpolateType::kFlat) {
        ss_ << "flat ";
      }

      // not handle other type and sampling
    } break;

    default:
      break;
  }
}

void AstPrinter::Visit(ast::Expression* expression) {
  switch (expression->GetType()) {
    case ast::ExpressionType::kBoolLiteral: {
      auto* literal = static_cast<ast::BoolLiteralExp*>(expression);
      ss_ << (literal->value ? "true" : "false");
    } break;

    case ast::ExpressionType::kIntLiteral: {
      auto* literal = static_cast<ast::IntLiteralExp*>(expression);
      ss_ << std::to_string(literal->value);
    } break;

    case ast::ExpressionType::kFloatLiteral: {
      auto* literal = static_cast<ast::FloatLiteralExp*>(expression);
      ss_ << std::to_string(literal->value);
    } break;

    case ast::ExpressionType::kIdentifier: {
      auto* ident = static_cast<ast::IdentifierExp*>(expression);
      ident->ident->Accept(this);

      auto global_var = func_->GetGlobalVariable(ident->ident->name);

      if (global_var && global_var->GetType() == ast::VariableType::kVar) {
        auto var = static_cast<ast::Var*>(global_var);
        if (var->address_space) {
          // this is a uniform variable
          ss_ << ".inner";
        }
      }
    } break;

    case ast::ExpressionType::kFuncCall: {
      auto* call = static_cast<ast::FunctionCallExp*>(expression);

      if (call->ident->ident->name == "textureSample") {
        // textureSample(texture, sampler, uv) -> texture(texture, uv)
        RegisterSampler(call->args[0], call->args[1]);

        ss_ << "texture(";
        call->args[0]->Accept(this);
        ss_ << ", ";
        call->args[2]->Accept(this);
        ss_ << ")";
        return;
      } else if (call->ident->ident->name == "textureSampleLevel") {
        if (call->args.size() != 4) {
          has_error_ = true;
          return;
        }
        // textureSampleLevel(texture, sampler, uv, level) ->
        // textureLod(texture, uv, level)
        RegisterSampler(call->args[0], call->args[1]);

        ss_ << "textureLod(";
        call->args[0]->Accept(this);
        ss_ << ", ";
        call->args[2]->Accept(this);
        ss_ << ", ";
        call->args[3]->Accept(this);
        ss_ << ")";
        return;
      } else if (call->ident->ident->name == "textureLoad") {
        if (call->args.size() != 3) {
          has_error_ = true;
          return;
        }
        // textureLoad(texture, coord, level) -> texelFetch(texture, coord,
        // level). Only texture_2d is currently supported.
        ss_ << "texelFetch(";
        call->args[0]->Accept(this);
        ss_ << ", ";
        call->args[1]->Accept(this);
        ss_ << ", ";
        call->args[2]->Accept(this);
        ss_ << ")";
        return;
      } else if (call->ident->ident->name == "textureDimensions") {
        if (call->args.empty() || call->args.size() > 2) {
          has_error_ = true;
          return;
        }
        // textureDimensions(texture, x) -> textureSize(texture, x)
        // Only texture_2d is currently supported.
        ss_ << "uvec2(textureSize(";
        call->args[0]->Accept(this);
        ss_ << ", ";
        if (call->args.size() == 2) {
          call->args[1]->Accept(this);
        } else {
          ss_ << "0";
        }
        ss_ << "))";
        return;
      } else if (call->ident->ident->name == "select") {
        if (call->args.size() != 3) {
          has_error_ = true;
          return;
        }

        // GLSL's ternary operator requires a scalar condition. When the local
        // syntax exposes matching vector widths, use an on-demand helper for
        // WGSL's component-wise select; otherwise preserve the scalar path.
        LocallyKnownVectorType value_type =
            TryGetLocallyKnownVectorType(call->args[0]);
        if (!value_type.IsValid()) {
          value_type = TryGetLocallyKnownVectorType(call->args[1]);
        }
        const LocallyKnownVectorType condition_type =
            TryGetLocallyKnownVectorType(call->args[2]);
        if (condition_type.IsValid() && value_type.IsValid() &&
            condition_type.width == value_type.width) {
          RequireSelectType(value_type);
          ss_ << "wgx_select(";
          call->args[0]->Accept(this);
          ss_ << ", ";
          call->args[1]->Accept(this);
          ss_ << ", ";
          call->args[2]->Accept(this);
          ss_ << ")";
          return;
        }

        ss_ << "(";
        call->args[2]->Accept(this);
        ss_ << " ? ";
        call->args[1]->Accept(this);
        ss_ << " : ";
        call->args[0]->Accept(this);
        ss_ << ")";
        return;
      }

      ast::Type type{call->ident};

      if (type.IsArray()) {
        auto array = type.AsArray();
        ast::Type inner_type{array.type};

        WriteType(inner_type);
        ss_ << "[" << static_cast<ast::IntLiteralExp*>(array.size)->value
            << "]";
      } else {
        WriteType(type);
      }
      ss_ << "(";
      for (size_t i = 0; i < call->args.size(); ++i) {
        call->args[i]->Accept(this);

        if (i != call->args.size() - 1) {
          ss_ << ", ";
        }
      }
      ss_ << ")";
    } break;

    case ast::ExpressionType::kParenExp: {
      auto* paren = static_cast<ast::ParenExp*>(expression);
      ss_ << "(";

      for (auto* exp : paren->exps) {
        exp->Accept(this);
      }

      ss_ << ")";
    } break;

    case ast::ExpressionType::kUnaryExp: {
      auto* unary = static_cast<ast::UnaryExp*>(expression);
      switch (unary->op) {
        case ast::UnaryOp::kAddressOf:
          ss_ << "&";
          break;
        case ast::UnaryOp::kComplement:
          ss_ << "~";
          break;
        case ast::UnaryOp::kIndirection:
          ss_ << "*";
          break;
        case ast::UnaryOp::kNegation:
          ss_ << "-";
          break;
        case ast::UnaryOp::kNot:
          ss_ << "!";
          break;

        default:
          break;
      }
      unary->exp->Accept(this);
    } break;

    case ast::ExpressionType::kBinaryExp: {
      auto* binary = static_cast<ast::BinaryExp*>(expression);
      const char* vector_builtin = GetVectorComparisonBuiltin(binary->op);
      if (vector_builtin != nullptr) {
        LocallyKnownVectorType operand_type =
            TryGetLocallyKnownVectorType(binary->lhs);
        if (!operand_type.IsValid()) {
          operand_type = TryGetLocallyKnownVectorType(binary->rhs);
        }

        if (operand_type.IsBoolean()) {
          has_error_ = true;
          return;
        }
        if (operand_type.IsValid()) {
          ss_ << vector_builtin << "(";
          binary->lhs->Accept(this);
          ss_ << ", ";
          binary->rhs->Accept(this);
          ss_ << ")";
          break;
        }
      }

      binary->lhs->Accept(this);
      ss_ << " " << ast::op_to_string(binary->op) << " ";
      binary->rhs->Accept(this);
    } break;

    case ast::ExpressionType::kIndexAccessor: {
      auto* index = static_cast<ast::IndexAccessorExp*>(expression);
      index->obj->Accept(this);
      ss_ << "[";
      index->idx->Accept(this);
      ss_ << "]";
    } break;

    case ast::ExpressionType::kMemberAccessor: {
      auto* member = static_cast<ast::MemberAccessor*>(expression);

      member->obj->Accept(this);

      ss_ << ".";
      member->member->Accept(this);
    } break;

    default:
      break;
  }
}

void AstPrinter::Visit(ast::Function* function) {
  WriteType(function->return_type);

  ss_ << " ";
  ss_ << GetOutputName(FindDeclSymbol(function->name), function->name->name);
  ss_ << "(";

  for (size_t i = 0; i < function->params.size(); ++i) {
    function->params[i]->Accept(this);

    if (i != function->params.size() - 1) {
      ss_ << ", ";
    }
  }

  ss_ << ")" << std::endl;

  function->body->Accept(this);

  ss_ << std::endl;
}

void AstPrinter::Visit(ast::Identifier* identifier) {
  const auto* symbol = FindSymbol(identifier);
  if (symbol == nullptr) {
    symbol = FindDeclSymbol(identifier);
  }
  ss_ << GetOutputName(symbol, identifier->name);
}

void AstPrinter::Visit(ast::Statement* statement) {
  switch (statement->GetType()) {
    case ast::StatementType::kAssign: {
      auto* assign = static_cast<ast::AssignStatement*>(statement);
      assign->lhs->Accept(this);

      ss_ << " ";
      if (assign->op.has_value()) {
        ss_ << ast::op_to_string(*assign->op);
      }
      ss_ << "=";
      ss_ << " ";

      assign->rhs->Accept(this);
      ss_ << ";" << std::endl;
    } break;
    case ast::StatementType::kBlock: {
      auto* block = static_cast<ast::BlockStatement*>(statement);
      ss_ << "{" << std::endl;

      for (auto* stmt : block->statements) {
        stmt->Accept(this);
      }

      ss_ << "}" << std::endl;
    } break;

    case wgx::ast::StatementType::kBreak:
      ss_ << "break;" << std::endl;
      break;

    case ast::StatementType::kCase: {
      auto* case_stmt = static_cast<ast::CaseStatement*>(statement);

      for (auto* selector : case_stmt->selectors) {
        selector->Accept(this);
        ss_ << ":" << std::endl;
      }

      if (case_stmt->body) {
        case_stmt->body->Accept(this);
        ss_ << std::endl;
      }
    } break;

    case ast::StatementType::kCall: {
      auto* call = static_cast<ast::CallStatement*>(statement);
      call->expr->Accept(this);
      ss_ << ";" << std::endl;
    } break;

    case ast::StatementType::kContinue:
      ss_ << "continue;" << std::endl;
      break;

    case ast::StatementType::kDiscard:
      ss_ << "discard;" << std::endl;
      break;

    case ast::StatementType::kIf: {
      auto* if_stmt = static_cast<ast::IfStatement*>(statement);

      ss_ << "if (";
      if_stmt->condition->Accept(this);
      ss_ << ") ";
      if (if_stmt->body) {
        if_stmt->body->Accept(this);
      } else {
        ss_ << "{ }" << std::endl;
      }

      if (if_stmt->else_stmt) {
        ss_ << "else ";
        if_stmt->else_stmt->Accept(this);
      }
    } break;

    case ast::StatementType::kLoop: {
      auto* loop = static_cast<ast::LoopStatement*>(statement);
      ss_ << "while (true) {" << std::endl;

      loop->body->Accept(this);

      loop->continuing->Accept(this);
      ss_ << "}" << std::endl;
    } break;

    case ast::StatementType::kReturn: {
      auto* ret = static_cast<ast::ReturnStatement*>(statement);
      ss_ << "return ";

      if (ret->value) {
        ret->value->Accept(this);
      }
      ss_ << ";" << std::endl;
    } break;

    case ast::StatementType::kSwitch: {
      auto* sw = static_cast<ast::SwitchStatement*>(statement);

      ss_ << "switch ";
      if (sw->condition->GetType() != ast::ExpressionType::kParenExp) {
        ss_ << "(";
      }
      sw->condition->Accept(this);
      if (sw->condition->GetType() != ast::ExpressionType::kParenExp) {
        ss_ << ")";
      }
      ss_ << " {" << std::endl;

      for (auto* case_stmt : sw->body) {
        case_stmt->Accept(this);
      }

      ss_ << "}" << std::endl;

    } break;

    case ast::StatementType::kVarDecl: {
      auto* var_decl = static_cast<ast::VarDeclStatement*>(statement);
      var_decl->variable->Accept(this);
    } break;

    case ast::StatementType::kIncDecl: {
      auto* inc = static_cast<ast::IncrementDeclStatement*>(statement);
      inc->lhs->Accept(this);

      if (inc->increment) {
        ss_ << "++";
      } else {
        ss_ << "--";
      }
      ss_ << ";" << std::endl;
    } break;

    case ast::StatementType::kForLoop: {
      auto* for_loop = static_cast<ast::ForLoopStatement*>(statement);

      ss_ << "for (";
      if (for_loop->initializer) {
        for_loop->initializer->Accept(this);
        ss_.seekp(-1, ss_.cur);  // remove the std::endl
      } else {
        ss_ << ";";
      }

      if (for_loop->condition) {
        for_loop->condition->Accept(this);
      }

      ss_ << ";";

      if (for_loop->continuing) {
        for_loop->continuing->Accept(this);
        ss_.seekp(-2, ss_.cur);  // remove the semicolon ()
      }

      ss_ << ")" << std::endl;
      for_loop->body->Accept(this);
      ss_ << std::endl;
    } break;

    case ast::StatementType::kWhileLoop: {
      auto* while_loop = static_cast<ast::WhileLoopStatement*>(statement);
      ss_ << "while (" << std::endl;
      while_loop->condition->Accept(this);
      ss_ << ")" << std::endl;
      while_loop->body->Accept(this);
      ss_ << std::endl;
    } break;

    case ast::StatementType::kBreakIf: {
      auto* break_if = static_cast<ast::BreakIfStatement*>(statement);

      ss_ << "if (";
      break_if->condition->Accept(this);
      ss_ << ") break;" << std::endl;
    } break;

    default:
      break;
  }
}

void AstPrinter::Visit(ast::CaseSelector* case_selector) {
  if (case_selector->IsDefault()) {
    ss_ << "default";
  } else {
    ss_ << "case ";
    case_selector->expr->Accept(this);
  }
}

void AstPrinter::Visit(ast::TypeDecl* type_decl) {
  if (type_decl->GetType() == ast::TypeDeclType::kStruct) {
    auto* struct_decl = static_cast<ast::StructDecl*>(type_decl);
    ss_ << "struct ";
    ss_ << GetOutputName(FindDeclSymbol(struct_decl->name),
                         struct_decl->name->name);
    ss_ << " {" << std::endl;

    for (auto* member : struct_decl->members) {
      member->Accept(this);
    }

    ss_ << "};" << std::endl;
  } else if (type_decl->GetType() == ast::TypeDeclType::kAlias) {
    auto* alias = static_cast<ast::Alias*>(type_decl);
    ss_ << "typedef ";
    WriteType(alias->type);
    ss_ << " ";
    ss_ << GetOutputName(FindDeclSymbol(alias->name), alias->name->name);
    ss_ << ";" << std::endl;
  }
}

void AstPrinter::Visit(ast::StructMember* struct_member) {
  ss_ << "\t";
  WriteType(struct_member->type);
  ss_ << " ";
  ss_ << GetOutputName(FindDeclSymbol(struct_member->name),
                       struct_member->name->name);

  if (struct_member->type.IsArray()) {
    auto array = struct_member->type.AsArray();
    ss_ << "[" << static_cast<ast::IntLiteralExp*>(array.size)->value << "]";
  }

  ss_ << ";" << std::endl;
}

void AstPrinter::Visit(ast::Variable* variable) {
  if (variable->GetType() == ast::VariableType::kConst) {
    auto* const_var = static_cast<ast::ConstVar*>(variable);

    ss_ << "const ";
    WriteType(const_var->type);

    ss_ << " ";
    ss_ << GetOutputName(FindDeclSymbol(variable->name), variable->name->name);
    ss_ << " = ";

    const_var->initializer->Accept(this);

    ss_ << ";" << std::endl;
  } else if (variable->GetType() == ast::VariableType::kVar) {
    auto* var = static_cast<ast::Var*>(variable);

    if (var->address_space) {
      RegisterBindGroupEntry(var);
      WriteUniformVariable(var);
    } else {
      if (var->type.expr->ident->name == "sampler") {
        // skip sampler uniform since glsl doesn't support it in shader
        // the binding group register will be handled during statement visit
        return;
      }

      if (var->type.expr->ident->name == "texture_2d") {
        RegisterBindGroupEntry(var);

        if (CanUseSlotBinding()) {
          // if GLSL supports slot binding for texture, write the layout binding
          ss_ << "layout ( binding = " << texture_index_ << ") ";
        }
        ss_ << "uniform ";
        texture_index_++;
      }

      WriteType(var->type);

      ss_ << " ";

      ss_ << GetOutputName(FindDeclSymbol(var->name), var->name->name);

      if (var->type.IsArray()) {
        auto array = var->type.AsArray();
        ss_ << "[" << static_cast<ast::IntLiteralExp*>(array.size)->value
            << "]";
      }

      if (var->initializer) {
        ss_ << " = ";
        var->initializer->Accept(this);
      }

      ss_ << ";" << std::endl;
    }
  } else if (variable->GetType() == ast::VariableType::kParameter) {
    WriteType(variable->type);

    ss_ << " ";
    ss_ << GetOutputName(FindDeclSymbol(variable->name), variable->name->name);
  } else if (variable->GetType() == ast::VariableType::kLet) {
    WriteType(variable->type);

    ss_ << " ";
    ss_ << GetOutputName(FindDeclSymbol(variable->name), variable->name->name);

    if (variable->initializer) {
      ss_ << " = ";
      variable->initializer->Accept(this);
    }

    ss_ << ";" << std::endl;
  }
}

bool AstPrinter::Write() {
  // write version header first
  preamble_ss_ << "#version " << options_.major_version
               << options_.minor_version << "0 ";

  if (options_.standard == GlslOptions::Standard::kDesktop) {
    preamble_ss_ << "core" << std::endl;
  } else {
    preamble_ss_ << "es" << std::endl;
  }

  preamble_ss_ << std::endl;

  // Every extension is caller-requested through GlslOptions::extensions.
  // Extensions that need extra source-side handling are detected by name:
  //  - GL_KHR_blend_equation_advanced marks the output with blend_support.
  //  - GL_EXT_shader_framebuffer_fetch turns the color output into inout; the
  //    @color input that reads the current pixel is handled in WriteMainFunc.
  // The two flags are inferred purely from the extension list, matching how the
  // caller signals these paths — no AST scan needed.
  const auto& extensions = options_.extensions;

  needs_advanced_blend_ = false;
  needs_fb_fetch_ = false;
  if (func_->GetFunction()->GetPipelineStage() ==
      ast::PipelineStage::kFragment) {
    for (const auto& extension : extensions) {
      if (extension == "GL_KHR_blend_equation_advanced") {
        needs_advanced_blend_ = true;
      } else if (extension == "GL_EXT_shader_framebuffer_fetch") {
        needs_fb_fetch_ = true;
      }
    }
  }

  // Emit every required #extension on a single generic path. New extensions
  // that only need a declaration can be added through GlslOptions::extensions
  // without touching this code.
  for (const auto& extension : extensions) {
    preamble_ss_ << "#extension " << extension << " : require" << std::endl;
  }
  if (!extensions.empty()) {
    preamble_ss_ << std::endl;
  }

  if (options_.standard == GlslOptions::Standard::kES &&
      func_->GetFunction()->GetPipelineStage() ==
          ast::PipelineStage::kFragment) {
    // GLES needs define the default precision
    preamble_ss_ << "precision highp float;" << std::endl;
    preamble_ss_ << "precision highp int;" << std::endl;
    preamble_ss_ << std::endl;
  }

  // write input of this entry point function
  WriteInput();

  // write output of this entry point function
  WriteOutput();

  if (has_error_) {
    return false;
  }

  ss_ << std::endl;

  // visit all type decls
  for (auto* type_decl : func_->GetTypeDecls()) {
    type_decl->Accept(this);
  }

  if (has_error_) {
    return false;
  }

  // visit all global declarations
  for (auto* global_decl : func_->GetGlobalDeclarations()) {
    global_decl->Accept(this);
  }

  if (has_error_) {
    return false;
  }

  // visit all functions
  for (auto* func : func_->GetFunctions()) {
    func->Accept(this);
  }

  if (has_error_) {
    return false;
  }

  // visit entry point function
  func_->GetFunction()->Accept(this);

  if (has_error_) {
    return false;
  }

  WriteMainFunc();

  // Helper requirements are complete after all expressions have been printed.
  if (!required_select_types_.empty()) {
    preamble_ss_ << BuildSelectHelpers();
  }

  return true;
}

std::string AstPrinter::BuildSelectHelpers() const {
  // For each required value type, emit one component-wise overload. For
  // example, a vec2 overload is:
  //
  // vec2 wgx_select(vec2 false_value, vec2 true_value, bvec2 condition) {
  //   return vec2(condition.x ? true_value.x : false_value.x,
  //               condition.y ? true_value.y : false_value.y);
  // }
  std::stringstream helpers;
  constexpr std::array<const char*, 4> kComponents = {"x", "y", "z", "w"};

  for (const auto& type : required_select_types_) {
    helpers << type.glsl_name << " wgx_select(" << type.glsl_name
            << " false_value, " << type.glsl_name << " true_value, bvec"
            << type.width << " condition) { return " << type.glsl_name << "(";
    for (size_t component = 0; component < type.width; ++component) {
      if (component != 0) {
        helpers << ", ";
      }
      helpers << "condition." << kComponents[component] << " ? true_value."
              << kComponents[component] << " : false_value."
              << kComponents[component];
    }
    helpers << "); }\n";
  }
  if (!required_select_types_.empty()) {
    helpers << "\n";
  }

  return helpers.str();
}

std::string AstPrinter::GetResult() const {
  return preamble_ss_.str() + ss_.str();
}

void AstPrinter::WriteType(const ast::Type& type) {
  if (type.expr == nullptr) {
    ss_ << "void";
    return;
  }

  if (type.expr->GetType() == ast::ExpressionType::kIntLiteral) {
    ss_ << "int";
    return;
  } else if (type.expr->GetType() == ast::ExpressionType::kFloatLiteral) {
    ss_ << "float";
    return;
  } else if (type.expr->GetType() == ast::ExpressionType::kBoolLiteral) {
    ss_ << "bool";
    return;
  }

  const auto& name = type.expr->ident->name;

  if (name == "vec2" || name == "vec3" || name == "vec4") {
    if (type.expr->ident->args.size() == 1 &&
        type.expr->ident->args[0]->GetType() ==
            ast::ExpressionType::kIdentifier) {
      const auto& type_name =
          static_cast<ast::IdentifierExp*>(type.expr->ident->args[0])
              ->ident->name;

      if (type_name == "bool") {
        ss_ << "b";
      } else if (type_name == "i32") {
        ss_ << "i";
      } else if (type_name == "u32") {
        ss_ << "u";
      } else if (type_name == "f64") {
        ss_ << "d";
      }
    }
    ss_ << name;

  } else if (name == "mat4x4" || name == "mat3x3" || name == "mat2x2" ||
             name == "mat2x3" || name == "mat2x4" || name == "mat4x2" ||
             name == "mat4x3" || name == "mat3x4" || name == "mat3x2") {
    if (type.expr->ident->args.size() == 1 &&
        type.expr->ident->args[0]->GetType() ==
            ast::ExpressionType::kIdentifier) {
      const auto& type_name =
          static_cast<ast::IdentifierExp*>(type.expr->ident->args[0])
              ->ident->name;

      if (type_name == "bool") {
        ss_ << "b";
      } else if (type_name == "i32") {
        ss_ << "i";
      } else if (type_name == "u32") {
        ss_ << "u";
      } else if (type_name == "f64") {
        ss_ << "d";
      }
    }

    if (name == "mat4x4") {
      ss_ << "mat4";
    } else if (name == "mat3x3") {
      ss_ << "mat3";
    } else if (name == "mat2x2") {
      ss_ << "mat2";
    } else {
      ss_ << name;
    }
  } else if (name == "i32") {
    ss_ << "int";
  } else if (name == "u32") {
    ss_ << "uint";
  } else if (name == "f32") {
    ss_ << "float";
  } else if (name == "texture_3d") {
    ss_ << "sampler3D";
  } else if (name == "texture_2d") {
    // The type argument is the shader-visible sampled type, not the texture
    // storage width. For example, RGBA16Uint is texture_2d<u32> and lowers to
    // usampler2D, whose texture loads return uvec4.
    if (type.expr->ident->args.size() == 1 &&
        type.expr->ident->args[0]->GetType() ==
            ast::ExpressionType::kIdentifier) {
      const auto& sampled_type =
          static_cast<ast::IdentifierExp*>(type.expr->ident->args[0])
              ->ident->name;
      // In GLSL ES, sampler precision also determines the precision of texture
      // lookup results. Use highp to preserve WGSL's 32-bit i32/u32 contract;
      // desktop GLSL does not require a precision qualifier.
      if (sampled_type == "u32") {
        if (options_.standard == GlslOptions::Standard::kES) {
          ss_ << "highp ";
        }
        ss_ << "u";
      } else if (sampled_type == "i32") {
        if (options_.standard == GlslOptions::Standard::kES) {
          ss_ << "highp ";
        }
        ss_ << "i";
      }
    }
    ss_ << "sampler2D";
  } else if (name == "texture_1d") {
    ss_ << "sampler1D";
  } else if (type.IsArray()) {
    auto array = type.AsArray();

    ast::Type inner_type{array.type};

    WriteType(inner_type);
  } else {
    ss_ << GetOutputName(FindSymbol(type.expr), name);
  }
}

void AstPrinter::WriteAttribute(ast::Variable* variable, bool input) {
  auto pipeline_stage = func_->GetFunction()->GetPipelineStage();

  auto attr = variable->GetAttribute(ast::AttributeType::kLocation);

  if (attr) {
    WriteLocation(static_cast<ast::LocationAttribute*>(attr), pipeline_stage,
                  input);
  }

  auto interpolate = variable->GetAttribute(ast::AttributeType::kInterpolate);
  if (interpolate) {
    interpolate->Accept(this);
  }

  if (input) {
    ss_ << "in ";
  } else {
    ss_ << "out ";
  }

  WriteType(variable->type);

  ss_ << " ";
  ss_ << GetInterfaceVariableName(variable->name, attr, input);
  ss_ << ";" << std::endl;
}

void AstPrinter::WriteAttribute(ast::StructMember* member, bool input) {
  auto pipeline_stage = func_->GetFunction()->GetPipelineStage();

  auto attr = member->GetAttribute(ast::AttributeType::kLocation);
  auto blend_src = member->GetAttribute(ast::AttributeType::kBlendSrc);

  if (attr && blend_src && !input &&
      pipeline_stage == ast::PipelineStage::kFragment) {
    ss_ << "layout(location = "
        << static_cast<ast::LocationAttribute*>(attr)->index << ", index = "
        << static_cast<ast::BlendSrcAttribute*>(blend_src)->index << ") ";
  } else if (attr) {
    WriteLocation(attr, pipeline_stage, input);
  }

  auto interpolate = member->GetAttribute(ast::AttributeType::kInterpolate);
  if (interpolate) {
    interpolate->Accept(this);
  }

  if (input) {
    ss_ << "in ";
  } else {
    ss_ << "out ";
  }

  WriteType(member->type);

  ss_ << " ";
  ss_ << GetInterfaceVariableName(member->name, attr, input);
  ss_ << ";" << std::endl;
}

void AstPrinter::WriteLocation(ast::Attribute* location,
                               ast::PipelineStage stage, bool input) {
  if (options_.standard == GlslOptions::Standard::kDesktop) {
    // OpenGL 3.3 needs location for both program and shader stage inputs and
    // outputs
    location->Accept(this);
  } else {
    if (options_.major_version == 3 && options_.minor_version > 0) {
      // OpenGL ES 3.1 and 3.2 needs location for both program and stage inputs
      // and outputs
      location->Accept(this);
    } else {
      if (stage == ast::PipelineStage::kVertex && input) {
        // OpenGL ES 3.0 needs location for program inputs
        location->Accept(this);
      } else if (stage == ast::PipelineStage::kFragment && !input) {
        // OpenGL ES 3.0 needs location for program outputs
        location->Accept(this);
      }
    }
  }
}

void AstPrinter::WriteUniformVariable(ast::Var* var) {
  if (var->address_space->GetType() != ast::ExpressionType::kIdentifier) {
    has_error_ = true;
    return;
  }

  auto* address_space =
      static_cast<ast::IdentifierExp*>(var->address_space)->ident;
  const bool uniform = address_space->name == "uniform";
  const bool storage = address_space->name == "storage";
  if (!uniform && !storage) {
    has_error_ = true;
    return;
  }

  ss_ << "layout ( ";
  if (storage) {
    ss_ << "binding = " << storage_index_++ << ", ";
  } else if (CanUseSlotBinding()) {
    ss_ << "binding = " << ubo_index_++ << ", ";
  } else {
    ubo_index_++;  // for reflaction
  }

  ss_ << (storage ? "std430 ) readonly buffer " : "std140 ) uniform ");
#ifdef WGX_OUTPUT_ORIGINAL_NAME
  ss_ << var->name->name << "block_ubo"
      << " {" << std::endl;
#else
  ss_ << var->name->name << " {" << std::endl;
#endif

  WriteType(var->type);

  ss_ << (storage ? " inner[] ;" : " inner ;") << std::endl;

  ss_ << "} ";
  var->name->Accept(this);
  ss_ << ";" << std::endl;
}

void AstPrinter::WriteInput() {
  auto entry_point = func_->GetFunction();

  for (auto& param : entry_point->params) {
    if (param->type.IsBuiltin() &&
        param->GetAttribute(ast::AttributeType::kLocation)) {
      WriteAttribute(param, true);
    } else {
      auto type_decl = func_->GetTypeDecl(param->type.expr->ident->name);

      if (type_decl == nullptr) {
        continue;
      }

      if (type_decl->GetType() == ast::TypeDeclType::kAlias) {
        type_decl = func_->GetTypeDecl(
            static_cast<ast::Alias*>(type_decl)->type.expr->ident->name);
      }

      if (type_decl == nullptr) {
        continue;
      }

      if (type_decl->GetType() == ast::TypeDeclType::kStruct) {
        auto struct_decl = static_cast<ast::StructDecl*>(type_decl);

        for (auto& member : struct_decl->members) {
          if (member->GetAttribute(ast::AttributeType::kLocation)) {
            WriteAttribute(member, true);
          }
        }
      }
    }
  }
}

void AstPrinter::WriteOutput() {
  auto entry_point = func_->GetFunction();

  const auto& type = entry_point->return_type;
  const auto& attrs = entry_point->return_type_attrs;

  if (type.IsBuiltin() && attrs.empty()) {
    if (entry_point->GetPipelineStage() == ast::PipelineStage::kVertex) {
      // vertex function must have at least one output for gl_Position
      has_error_ = true;
      return;
    }
  }

  if (type.IsBuiltin()) {
    if (type.expr->ident->name == "void") {
      return;
    }

    ast::LocationAttribute* attr = nullptr;

    for (auto& attr_ : attrs) {
      if (attr_->GetType() == ast::AttributeType::kLocation) {
        attr = static_cast<ast::LocationAttribute*>(attr_);
        break;
      }
    }

    if (attr == nullptr) {
      return;
    }

    if (needs_advanced_blend_ &&
        entry_point->GetPipelineStage() == ast::PipelineStage::kFragment) {
      // Mark the fragment color output as supporting every advanced blend
      // equation, which GL_KHR_blend_equation_advanced requires before any
      // advanced blend equation can be applied to this output.
      ss_ << "layout(blend_support_all_equations) out;" << std::endl;
      ss_ << "layout(location = " << attr->index << ") ";
    } else {
      WriteLocation(attr, entry_point->GetPipelineStage(), false);
    }
    if (needs_fb_fetch_) {
      ss_ << " inout ";
    } else {
      ss_ << " out ";
    }

    WriteType(type);

    if (entry_point->GetPipelineStage() == ast::PipelineStage::kFragment) {
      ss_ << " fragColor;" << std::endl;
    } else {
      ss_ << " vsOut;" << std::endl;
    }
  } else {
    auto type_decl = func_->GetTypeDecl(type.expr->ident->name);

    if (type_decl == nullptr) {
      has_error_ = true;
      return;
    }

    if (type_decl->GetType() == ast::TypeDeclType::kAlias) {
      type_decl = func_->GetTypeDecl(
          static_cast<ast::Alias*>(type_decl)->type.expr->ident->name);
    }

    if (type_decl == nullptr ||
        type_decl->GetType() != ast::TypeDeclType::kStruct) {
      has_error_ = true;
      return;
    }

    auto struct_decl = static_cast<ast::StructDecl*>(type_decl);

    for (auto& member : struct_decl->members) {
      if (!member->GetAttribute(ast::AttributeType::kLocation)) {
        continue;
      }
      WriteAttribute(member, false);
    }
  }
}

void AstPrinter::WriteMainFunc() {
  auto entry_point_func = func_->GetFunction();

  auto stage = entry_point_func->GetPipelineStage();

  ss_ << "void main() {" << std::endl;

  std::vector<ast::Identifier*> in_put_params{};

  // init input variable
  for (auto param : entry_point_func->params) {
    if (param->type.IsBuiltin()) {
      WriteType(param->type);
      ss_ << " ";
      param->name->Accept(this);
      ss_ << " = ";

      if (param->GetAttribute(ast::AttributeType::kBuiltin)) {
        auto builtin_attr = static_cast<ast::BuiltinAttribute*>(
            param->GetAttribute(ast::AttributeType::kBuiltin));

        WriteBuiltinVariable(param, builtin_attr);
      } else {
        if (param->GetAttribute(ast::AttributeType::kColor) != nullptr) {
          ss_ << "fragColor";
        } else {
          ss_ << GetInterfaceVariableName(
              param->name, param->GetAttribute(ast::AttributeType::kLocation),
              true);
        }
      }
      ss_ << ";" << std::endl;

      in_put_params.push_back(param->name);
    } else {
      auto type_decl = func_->GetTypeDecl(param->type.expr->ident->name);

      if (type_decl == nullptr) {
        continue;
      }

      if (type_decl->GetType() != ast::TypeDeclType::kStruct) {
        continue;
      }

      auto struct_decl = static_cast<ast::StructDecl*>(type_decl);

      WriteType(param->type);
      ss_ << " ";
      param->name->Accept(this);
      ss_ << ";" << std::endl;

      for (auto member : struct_decl->members) {
        auto attr = static_cast<ast::LocationAttribute*>(
            member->GetAttribute(ast::AttributeType::kLocation));
        auto builtin_attr = static_cast<ast::BuiltinAttribute*>(
            member->GetAttribute(ast::AttributeType::kBuiltin));

        if (attr == nullptr && builtin_attr == nullptr) {
          continue;
        }

        param->name->Accept(this);
        ss_ << ".";
        member->name->Accept(this);
        ss_ << " = ";

        if (builtin_attr) {
          WriteBuiltinVariable(param, builtin_attr);
        } else {
          ss_ << GetInterfaceVariableName(
              member->name, member->GetAttribute(ast::AttributeType::kLocation),
              true);
        }
        ss_ << ";" << std::endl;
      }

      in_put_params.emplace_back(param->name);
    }
  }

  ss_ << std::endl;

  WriteType(entry_point_func->return_type);

  ss_ << " entry_point_out = ";

  entry_point_func->name->Accept(this);

  ss_ << "(";

  for (size_t i = 0; i < in_put_params.size(); i++) {
    in_put_params[i]->Accept(this);

    if (i != in_put_params.size() - 1) {
      ss_ << ", ";
    }
  }
  ss_ << ");" << std::endl;

  if (entry_point_func->return_type.IsBuiltin()) {
    if (stage == ast::PipelineStage::kVertex) {
      auto pos_attr =
          GetBuiltinAttribute(entry_point_func->return_type_attrs, "position");

      if (pos_attr == nullptr) {
        has_error_ = true;
        return;
      }

      ss_ << "gl_Position = entry_point_out;" << std::endl;
    } else if (stage == ast::PipelineStage::kFragment) {
      ss_ << "fragColor = entry_point_out;" << std::endl;
    } else {
      has_error_ = true;
      return;
    }
  } else {
    auto type_decl =
        func_->GetTypeDecl(entry_point_func->return_type.expr->ident->name);

    if (type_decl->GetType() != ast::TypeDeclType::kStruct) {
      has_error_ = true;
      return;
    }

    auto struct_decl = static_cast<ast::StructDecl*>(type_decl);

    for (auto& member : struct_decl->members) {
      if (stage == ast::PipelineStage::kVertex &&
          GetBuiltinAttribute(member->attributes, "position")) {
        ss_ << "gl_Position = entry_point_out.";
        member->name->Accept(this);
        ss_ << ";" << std::endl;
        continue;
      }
      auto location = static_cast<ast::LocationAttribute*>(
          member->GetAttribute(ast::AttributeType::kLocation));

      if (location == nullptr) {
        continue;
      }

      ss_ << GetInterfaceVariableName(member->name, location, false);
      ss_ << " = entry_point_out.";
      member->name->Accept(this);
      ss_ << ";" << std::endl;
    }
  }

  ss_ << "}" << std::endl;
}

bool AstPrinter::CanUseSlotBinding() const {
  if (options_.standard == GlslOptions::Standard::kDesktop) {
    return options_.major_version >= 4 && options_.minor_version >= 2;
  } else {
    return options_.major_version >= 3 && options_.minor_version >= 1;
  }
}

ast::BuiltinAttribute* AstPrinter::GetBuiltinAttribute(
    const std::vector<ast::Attribute*>& attrs, const std::string_view& name) {
  for (auto& attr : attrs) {
    if (attr->GetType() == ast::AttributeType::kBuiltin) {
      auto builtin_attr = static_cast<ast::BuiltinAttribute*>(attr);

      if (builtin_attr->name == name) {
        return builtin_attr;
      }
    }
  }

  return nullptr;
}

void AstPrinter::RegisterBindGroupEntry(ast::Var* var) {
  auto group = static_cast<ast::GroupAttribute*>(
      var->GetAttribute(ast::AttributeType::kGroup));
  auto binding = static_cast<ast::BindingAttribute*>(
      var->GetAttribute(ast::AttributeType::kBinding));

  if (group == nullptr || binding == nullptr) {
    has_error_ = true;
    return;
  }

  auto bind_group = func_->GetBindGroup(group->index);

  if (bind_group == nullptr) {
    has_error_ = true;
    return;
  }

  auto bind_entry = bind_group->GetEntry(binding->index);

  if (bind_entry == nullptr) {
    has_error_ = true;
    return;
  }

  if (var->address_space) {
    // this is a uniform variable
    // This is a uniform variable. We only update the binding index here.
    // Reflection names (bind_entry->name) remain as the original WGSL/source
    // so we can bind the uniform variable to the correct binding point in GPU
    // HAL.
    bind_entry->index = bind_entry->type == BindingType::kStorageBuffer
                            ? storage_index_
                            : ubo_index_;
  } else if (var->type.expr->ident->name == "texture_2d") {
    bind_entry->index = texture_index_;
    // If target GLSL version not support binding slot in shader, we need to use
    // reflection name to query the uniform location at runtime. So we needs to
    // replace the binding name with resolved symbol name.
    // Only GL backend needs to do this.
    bind_entry->name =
        GetOutputName(FindDeclSymbol(var->name), var->name->name);
  }
}

void AstPrinter::RegisterSampler(ast::Expression* texture,
                                 ast::Expression* sampler) {
  if (texture->GetType() != ast::ExpressionType::kIdentifier ||
      sampler->GetType() != ast::ExpressionType::kIdentifier) {
    has_error_ = true;
    return;
  }

  auto texture_name = static_cast<ast::IdentifierExp*>(texture)->ident->name;
  auto sampler_name = static_cast<ast::IdentifierExp*>(sampler)->ident->name;

  auto texture_var = func_->GetGlobalVariable(texture_name);
  auto sampler_var = func_->GetGlobalVariable(sampler_name);

  if (texture_var == nullptr || sampler_var == nullptr) {
    has_error_ = true;
    return;
  }

  auto group_index = static_cast<ast::GroupAttribute*>(
                         texture_var->GetAttribute(ast::AttributeType::kGroup))
                         ->index;
  auto binding_index =
      static_cast<ast::BindingAttribute*>(
          texture_var->GetAttribute(ast::AttributeType::kBinding))
          ->index;

  auto group = func_->GetBindGroup(group_index);

  if (group == nullptr) {
    has_error_ = true;
    return;
  }

  auto texture_entry = group->GetEntry(binding_index);

  if (texture_entry == nullptr) {
    has_error_ = true;
    return;
  }

  auto sampler_group_index =
      static_cast<ast::GroupAttribute*>(
          sampler_var->GetAttribute(ast::AttributeType::kGroup))
          ->index;

  auto sampler_binding_index =
      static_cast<ast::BindingAttribute*>(
          sampler_var->GetAttribute(ast::AttributeType::kBinding))
          ->index;

  if (sampler_group_index != group_index) {
    group = func_->GetBindGroup(sampler_group_index);

    if (group == nullptr) {
      has_error_ = true;
      return;
    }
  }

  auto sampler_entry = group->GetEntry(sampler_binding_index);

  if (sampler_entry == nullptr) {
    has_error_ = true;
    return;
  }

  if (sampler_entry->units.has_value()) {
    auto& units = *sampler_entry->units;
    bool found = false;

    for (auto i : units) {
      if (i == texture_entry->index) {
        found = true;
        break;
      }
    }

    if (!found) {
      units.push_back(texture_entry->index);
    }

  } else {
    sampler_entry->units = {texture_entry->index};
  }
}

ShaderStage AstPrinter::GetShaderStage() const {
  switch (func_->GetFunction()->GetPipelineStage()) {
    case ast::PipelineStage::kVertex:
      return ShaderStage_kVertex;
    case ast::PipelineStage::kFragment:
      return ShaderStage_kFragment;
    default:
      return ShaderStage_kNone;
  }
}

void AstPrinter::WriteBuiltinVariable(ast::Parameter*,
                                      ast::BuiltinAttribute* builtin_attr) {
  if (builtin_attr->name == "position") {
    auto stage = func_->GetFunction()->GetPipelineStage();
    if (stage == ast::PipelineStage::kVertex) {
      ss_ << "gl_Position";
    } else {
      ss_ << "gl_FragCoord";
    }
  } else if (builtin_attr->name == "vertex_index") {
    ss_ << "uint(gl_VertexID)";
  } else if (builtin_attr->name == "instance_index") {
    ss_ << "uint(gl_InstanceID)";
  }
}

}  // namespace glsl
}  // namespace wgx
