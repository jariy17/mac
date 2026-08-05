#ifndef INTERPRETER_H
#define INTERPRETER_H

#include <cmath>                // fmod (modulo operator)
#include <memory>               // shared_ptr, make_shared
#include <string>               // string
#include <variant>              // get, holds_alternative (MacValue dispatch)
#include <vector>               // vector (statement lists, arguments)
#include <sstream>              // ostringstream (value stringification)
#include "Expr.h"               // expr::Expr<T>, Visitor<T>, all expression types
#include "Stmt.h"               // stmt::Stmt<T>, StmtVisitor<T>, all statement types
#include "MacValue.h"           // value::MacValue (runtime value variant)
#include "MacCallable.h"        // callable::MacCallable (function interface)
#include "MacFunction.h"        // callable::MacFunction (user-defined functions)
#include "MacLambda.h"          // callable::MacLambda (lambda expressions)
#include "MacClass.h"           // callable::MacClass (class objects)
#include "MacArray.h"           // collection::MacArray (array values)
#include "MacMap.h"             // collection::MacMap (map values)
#include "MacMeme.h"            // meme::MacMeme (meme template rendering)
#include "MacGif.h"             // meme::MacGif (GIF animation)
#include "GifLimits.h"          // meme::MAX_EDIT_SOURCE_FRAMES (edit block frame cap)
#include "VideoDecoder.h"       // meme::VideoDecoder (clip sampling for edit blocks)
#include "RenderSurface.h"      // meme::RenderSurface (pixel buffer)
#include "NativeRegistry.h"     // native_registry::all() (builtin function defs)
#include "MacEnum.h"            // enumeration::MacEnum, MacEnumDef (enum values)
#include "Environment.h"        // environment::Environment (variable scopes)
#include "RuntimeError.h"       // errors::RuntimeError
#include "Return.h"             // errors::Return, BreakException, ContinueException

using std::shared_ptr;
using std::make_shared;
using std::string;
using std::monostate;

namespace callable {
    class ComposedFunction : public MacCallable {
    public:
        ComposedFunction(std::shared_ptr<MacCallable> first, std::shared_ptr<MacCallable> second)
            : first(first), second(second) {}
        value::MacValue call(std::shared_ptr<interpreter::Interpreter> interp,
                             std::vector<value::MacValue> args) override {
            auto intermediate = first->call(interp, args);
            return second->call(interp, {intermediate});
        }
        int arity() override { return first->arity(); }
        std::string toString() override { return "<composed>"; }
    private:
        std::shared_ptr<MacCallable> first;
        std::shared_ptr<MacCallable> second;
    };
}

namespace callable {
    class EnumConstructor : public MacCallable {
    public:
        std::shared_ptr<enumeration::MacEnumDef> def;
        std::string variant;
        int fieldCount;

        EnumConstructor(std::shared_ptr<enumeration::MacEnumDef> d, const std::string& v, int fc)
            : def(d), variant(v), fieldCount(fc) {}

        value::MacValue call(std::shared_ptr<interpreter::Interpreter>,
                             std::vector<value::MacValue> args) override {
            auto inst = std::make_shared<enumeration::MacEnum>();
            inst->def = def;
            inst->tag = variant;
            inst->fieldValues = std::move(args);
            return value::MacValue(inst);
        }
        int arity() override { return fieldCount; }
        std::string toString() override { return "<" + def->name + "." + variant + ">"; }
    };
}

namespace interpreter {

    using MacValue = value::MacValue;

    class Interpreter : public expr::Visitor<MacValue>,
                        public stmt::StmtVisitor<MacValue>,
                        public std::enable_shared_from_this<Interpreter> {
    public:
        bool hadError = false;

        Interpreter() : globals(make_shared<environment::Environment>()), env(globals) {
            for (const auto& def : native_registry::all()) {
                globals->define(def.name, MacValue(def.factory()));
            }
        }

        // --- Expression visitors ---

        MacValue visitLiteralExpr(expr::Literal<MacValue>* expr) override {
            return std::visit([](auto&& val) -> MacValue { return val; }, expr->value);
        }

        MacValue visitGroupingExpr(expr::Grouping<MacValue>* expr) override {
            return evaluate(expr->expression);
        }

        MacValue visitUnaryExpr(expr::Unary<MacValue>* expr) override {
            MacValue right = evaluate(expr->right);

            // Operator overloading: check for dunder methods on class instances
            if (std::holds_alternative<shared_ptr<instance::MacInstance>>(right)) {
                auto inst = std::get<shared_ptr<instance::MacInstance>>(right);
                std::string dunder;
                switch (expr->operatorToken.type) {
                    case token::TokenType::MINUS: dunder = "__neg__"; break;
                    case token::TokenType::BANG:  dunder = "__not__"; break;
                    default: break;
                }
                if (!dunder.empty()) {
                    auto method = inst->getClass()->findMethod(dunder);
                    if (method) {
                        auto bound = method->bind(inst);
                        return bound->call(shared_from_this(), {});
                    }
                }
            }

            switch (expr->operatorToken.type) {
                case token::TokenType::MINUS:
                    checkNumberOperand(expr->operatorToken, right);
                    return -std::get<double>(right);
                case token::TokenType::BANG:
                    return !isTruthy(right);
                default:
                    break;
            }
            return monostate{};
        }

        MacValue visitBinaryExpr(expr::Binary<MacValue>* expr) override {
            MacValue left = evaluate(expr->left);
            MacValue right = evaluate(expr->right);

            // Operator overloading: check for dunder methods on class instances
            if (std::holds_alternative<shared_ptr<instance::MacInstance>>(left)) {
                auto inst = std::get<shared_ptr<instance::MacInstance>>(left);
                std::string dunder;
                switch (expr->operatorToken.type) {
                    case token::TokenType::PLUS:          dunder = "__add__"; break;
                    case token::TokenType::MINUS:         dunder = "__sub__"; break;
                    case token::TokenType::STAR:          dunder = "__mul__"; break;
                    case token::TokenType::SLASH:         dunder = "__div__"; break;
                    case token::TokenType::PERCENT:       dunder = "__mod__"; break;
                    case token::TokenType::EQUAL_EQUAL:   dunder = "__eq__"; break;
                    case token::TokenType::BANG_EQUAL:     dunder = "__ne__"; break;
                    case token::TokenType::LESS:          dunder = "__lt__"; break;
                    case token::TokenType::GREATER:       dunder = "__gt__"; break;
                    case token::TokenType::LESS_EQUAL:    dunder = "__le__"; break;
                    case token::TokenType::GREATER_EQUAL: dunder = "__ge__"; break;
                    default: break;
                }
                if (!dunder.empty()) {
                    auto method = inst->getClass()->findMethod(dunder);
                    if (method) {
                        auto bound = method->bind(inst);
                        return bound->call(shared_from_this(), {right});
                    }
                }
            }

            switch (expr->operatorToken.type) {
                case token::TokenType::MINUS:
                    checkNumberOperands(expr->operatorToken, left, right);
                    return std::get<double>(left) - std::get<double>(right);
                case token::TokenType::SLASH:
                    checkNumberOperands(expr->operatorToken, left, right);
                    if (std::get<double>(right) == 0) {
                        throw errors::RuntimeError(expr->operatorToken, "Division by zero.");
                    }
                    return std::get<double>(left) / std::get<double>(right);
                case token::TokenType::STAR:
                    checkNumberOperands(expr->operatorToken, left, right);
                    return std::get<double>(left) * std::get<double>(right);
                case token::TokenType::PERCENT:
                    checkNumberOperands(expr->operatorToken, left, right);
                    if (std::get<double>(right) == 0)
                        throw errors::RuntimeError(expr->operatorToken, "Modulo by zero.");
                    return std::fmod(std::get<double>(left), std::get<double>(right));
                case token::TokenType::PLUS:
                    if (std::holds_alternative<double>(left) && std::holds_alternative<double>(right)) {
                        return std::get<double>(left) + std::get<double>(right);
                    }
                    if (std::holds_alternative<string>(left) && std::holds_alternative<string>(right)) {
                        return std::get<string>(left) + std::get<string>(right);
                    }
                    // Auto-stringify: if either side is a string, convert the other
                    if (std::holds_alternative<string>(left)) {
                        return std::get<string>(left) + stringify(right);
                    }
                    if (std::holds_alternative<string>(right)) {
                        return stringify(left) + std::get<string>(right);
                    }
                    throw errors::RuntimeError(expr->operatorToken, "Operands must be two numbers or two strings.");
                case token::TokenType::GREATER:
                    checkNumberOperands(expr->operatorToken, left, right);
                    return std::get<double>(left) > std::get<double>(right);
                case token::TokenType::GREATER_EQUAL:
                    checkNumberOperands(expr->operatorToken, left, right);
                    return std::get<double>(left) >= std::get<double>(right);
                case token::TokenType::LESS:
                    checkNumberOperands(expr->operatorToken, left, right);
                    return std::get<double>(left) < std::get<double>(right);
                case token::TokenType::LESS_EQUAL:
                    checkNumberOperands(expr->operatorToken, left, right);
                    return std::get<double>(left) <= std::get<double>(right);
                case token::TokenType::BANG_EQUAL:
                    return !isEqual(left, right);
                case token::TokenType::EQUAL_EQUAL:
                    return isEqual(left, right);
                default:
                    break;
            }
            return monostate{};
        }

        MacValue visitVariableExpr(expr::Variable<MacValue>* expr) override {
            return lookUpVariable(expr->name, expr);
        }

        MacValue visitLogicalExpr(expr::Logical<MacValue>* expr) override {
            MacValue left = evaluate(expr->left);

            if (expr->operatorToken.type == token::TokenType::OR) {
                if (isTruthy(left)) return left;
            } else {
                if (!isTruthy(left)) return left;
            }

            return evaluate(expr->right);
        }

        MacValue visitCallExpr(expr::Call<MacValue>* expr) override {
            MacValue callee = evaluate(expr->callee);

            std::vector<MacValue> arguments;
            for (auto& argument : expr->arguments) {
                arguments.push_back(evaluate(argument));
            }

            if (!std::holds_alternative<shared_ptr<callable::MacCallable>>(callee)) {
                throw errors::RuntimeError(expr->paren, "Can only call functions and classes.");
            }

            auto function = std::get<shared_ptr<callable::MacCallable>>(callee);
            if (function->arity() != -1 && static_cast<int>(arguments.size()) != function->arity()) {
                throw errors::RuntimeError(expr->paren,
                    "Expected " + std::to_string(function->arity()) +
                    " arguments but got " + std::to_string(arguments.size()) + ".");
            }

            try {
                return function->call(shared_from_this(), arguments);
            } catch (const std::runtime_error& error) {
                throw errors::RuntimeError(expr->paren, error.what());
            }
        }

        MacValue visitAssignExpr(expr::Assign<MacValue>* expr) override {
            MacValue value = evaluate(expr->value);

            auto it = locals.find(static_cast<expr::Expr<MacValue>*>(expr));
            if (it != locals.end()) {
                env->assignAt(it->second, std::get<string>(expr->name.lexeme), value);
            } else {
                globals->assign(expr->name, value);
            }

            return value;
        }

        MacValue visitGetExpr(expr::Get<MacValue>* expr) override {
            MacValue object = evaluate(expr->object);
            if (std::holds_alternative<shared_ptr<instance::MacInstance>>(object)) {
                return std::get<shared_ptr<instance::MacInstance>>(object)->get(expr->name);
            }
            if (std::holds_alternative<shared_ptr<collection::MacMap>>(object)) {
                auto map = std::get<shared_ptr<collection::MacMap>>(object);
                auto key = std::get<string>(expr->name.lexeme);
                if (!map->has(key)) {
                    throw errors::RuntimeError(expr->name, "Undefined map key '" + key + "'.");
                }
                return map->get(key);
            }
            throw errors::RuntimeError(expr->name, "Only instances and maps have properties.");
        }

        MacValue visitSetExpr(expr::Set<MacValue>* expr) override {
            MacValue object = evaluate(expr->object);
            if (std::holds_alternative<shared_ptr<instance::MacInstance>>(object)) {
                MacValue value = evaluate(expr->value);
                std::get<shared_ptr<instance::MacInstance>>(object)->set(expr->name, value);
                return value;
            }
            if (std::holds_alternative<shared_ptr<collection::MacMap>>(object)) {
                MacValue value = evaluate(expr->value);
                auto map = std::get<shared_ptr<collection::MacMap>>(object);
                map->set(std::get<string>(expr->name.lexeme), value);
                return value;
            }
            throw errors::RuntimeError(expr->name, "Only instances and maps have fields.");
        }

        MacValue visitThisExpr(expr::This<MacValue>* expr) override {
            return lookUpVariable(expr->keyword, expr);
        }

        MacValue visitSuperExpr(expr::Super<MacValue>* expr) override {
            int distance = locals[static_cast<expr::Expr<MacValue>*>(expr)];
            auto superclass = std::get<shared_ptr<callable::MacCallable>>(
                env->getAt(distance, "super"));
            auto superclassPtr = std::dynamic_pointer_cast<callable::MacClass>(superclass);
            auto object = std::get<shared_ptr<instance::MacInstance>>(
                env->getAt(distance - 1, "this"));

            auto method = superclassPtr->findMethod(std::get<string>(expr->method.lexeme));
            if (method == nullptr) {
                throw errors::RuntimeError(expr->method,
                    "Undefined property '" + std::get<string>(expr->method.lexeme) + "'.");
            }
            return MacValue(std::static_pointer_cast<callable::MacCallable>(method->bind(object)));
        }

        // --- Statement visitors ---

        void visitExpressionStmt(stmt::ExpressionStmt<MacValue>* stm) override {
            evaluate(stm->expression);
        }

        void visitPrintStmt(stmt::PrintStmt<MacValue>* stm) override {
            MacValue value = evaluate(stm->expression);
            std::cout << stringify(value) << std::endl;
        }

        void visitVarStmt(stmt::VarStmt<MacValue>* stm) override {
            MacValue value = monostate{};
            if (stm->initializer != nullptr) {
                value = evaluate(stm->initializer);
            }
            env->define(std::get<string>(stm->name.lexeme), value, stm->isVal);
        }

        void visitBlockStmt(stmt::BlockStmt<MacValue>* stm) override {
            auto blockEnv = make_shared<environment::Environment>(env);
            executeBlock(stm->statements, blockEnv, stm->tailExpr);
        }

        void visitIfStmt(stmt::IfStmt<MacValue>* stm) override {
            if (isTruthy(evaluate(stm->condition))) {
                execute(stm->thenBranch);
            } else if (stm->elseBranch != nullptr) {
                execute(stm->elseBranch);
            }
        }

        void visitWhileStmt(stmt::WhileStmt<MacValue>* stm) override {
            while (isTruthy(evaluate(stm->condition))) {
                try {
                    execute(stm->body);
                } catch (const errors::BreakException&) {
                    break;
                } catch (const errors::ContinueException&) {
                    // continue to next iteration
                }
            }
        }

        void visitFunctionStmt(stmt::FunctionStmt<MacValue>* stm) override {
            auto function = make_shared<callable::MacFunction>(stm, env);
            env->define(std::get<string>(stm->name.lexeme),
                        MacValue(std::static_pointer_cast<callable::MacCallable>(function)));
        }

        void visitReturnStmt(stmt::ReturnStmt<MacValue>* stm) override {
            MacValue value = monostate{};
            if (stm->value != nullptr) {
                value = evaluate(stm->value);
            }
            throw errors::Return(value);
        }

        void visitClassStmt(stmt::ClassStmt<MacValue>* stm) override {
            shared_ptr<callable::MacClass> superclassPtr = nullptr;

            if (stm->superclass != nullptr) {
                MacValue superVal = evaluate(stm->superclass);
                if (!std::holds_alternative<shared_ptr<callable::MacCallable>>(superVal)) {
                    throw errors::RuntimeError(stm->superclass->name, "Superclass must be a class.");
                }
                superclassPtr = std::dynamic_pointer_cast<callable::MacClass>(
                    std::get<shared_ptr<callable::MacCallable>>(superVal));
                if (!superclassPtr) {
                    throw errors::RuntimeError(stm->superclass->name, "Superclass must be a class.");
                }
            }

            env->define(std::get<string>(stm->name.lexeme), monostate{});

            if (stm->superclass != nullptr) {
                env = make_shared<environment::Environment>(env);
                env->define("super", MacValue(std::static_pointer_cast<callable::MacCallable>(superclassPtr)));
            }

            std::unordered_map<string, shared_ptr<callable::MacFunction>> methods;
            for (auto& method : stm->methods) {
                auto function = make_shared<callable::MacFunction>(method.get(), env);
                methods[std::get<string>(method->name.lexeme)] = function;
            }

            auto klass = make_shared<callable::MacClass>(
                std::get<string>(stm->name.lexeme), superclassPtr, methods);

            if (stm->superclass != nullptr) {
                env = env->enclosing;
            }

            env->assign(stm->name, MacValue(std::static_pointer_cast<callable::MacCallable>(klass)));
        }

        void visitForInStmt(stmt::ForInStmt<MacValue>* stm) override {
            MacValue iterable = evaluate(stm->iterable);

            if (std::holds_alternative<shared_ptr<collection::MacArray>>(iterable)) {
                auto arr = std::get<shared_ptr<collection::MacArray>>(iterable);
                for (auto& elem : arr->elements) {
                    auto blockEnv = make_shared<environment::Environment>(env);
                    blockEnv->define(std::get<string>(stm->varName.lexeme), elem);
                    auto prevEnv = env;
                    env = blockEnv;
                    try {
                        execute(stm->body);
                    } catch (const errors::BreakException&) {
                        env = prevEnv;
                        break;
                    } catch (const errors::ContinueException&) {
                        // continue
                    } catch (...) {
                        env = prevEnv;
                        throw;
                    }
                    env = prevEnv;
                }
            } else if (std::holds_alternative<shared_ptr<collection::MacMap>>(iterable)) {
                auto map = std::get<shared_ptr<collection::MacMap>>(iterable);
                for (auto& [key, val] : map->entries) {
                    auto blockEnv = make_shared<environment::Environment>(env);
                    blockEnv->define(std::get<string>(stm->varName.lexeme), MacValue(key));
                    auto prevEnv = env;
                    env = blockEnv;
                    try {
                        execute(stm->body);
                    } catch (const errors::BreakException&) {
                        env = prevEnv;
                        break;
                    } catch (const errors::ContinueException&) {
                        // continue
                    } catch (...) {
                        env = prevEnv;
                        throw;
                    }
                    env = prevEnv;
                }
            } else {
                throw errors::RuntimeError(stm->varName, "Can only iterate over arrays and maps.");
            }
        }

        void visitBreakStmt(stmt::BreakStmt<MacValue>*) override {
            throw errors::BreakException();
        }

        void visitContinueStmt(stmt::ContinueStmt<MacValue>*) override {
            throw errors::ContinueException();
        }

        void visitStyleStmt(stmt::StyleStmt<MacValue>* stmt) override {
            auto map = std::make_shared<collection::MacMap>();
            for (auto& [key, val] : stmt->properties) {
                auto k = std::get<std::string>(key.lexeme);
                auto v = evaluate(val);
                map->set(k, v);
            }
            env->define(std::get<std::string>(stmt->name.lexeme), MacValue(map));
        }

        void visitEffectStmt(stmt::EffectStmt<MacValue>* stmt) override {
            // Same as var declaration — effect is just a named compose
            MacValue value = evaluate(stmt->value);
            env->define(std::get<std::string>(stmt->name.lexeme), value);
        }

        void visitEnumStmt(stmt::EnumStmt<MacValue>* stmt) override {
            auto def = std::make_shared<enumeration::MacEnumDef>();
            def->name = std::get<std::string>(stmt->name.lexeme);

            for (auto& variant : stmt->variants) {
                enumeration::VariantDef vd;
                vd.name = std::get<std::string>(variant.name.lexeme);
                for (auto& field : variant.fields) {
                    vd.fields.push_back(std::get<std::string>(field.lexeme));
                }
                def->variants.push_back(vd);
            }

            // Create a namespace map for Enum.Variant access
            auto nsMap = std::make_shared<collection::MacMap>();
            for (auto& vd : def->variants) {
                if (vd.fields.empty()) {
                    // Simple variant — pre-built MacEnum instance
                    auto inst = std::make_shared<enumeration::MacEnum>();
                    inst->def = def;
                    inst->tag = vd.name;
                    nsMap->set(vd.name, MacValue(inst));
                } else {
                    // Data variant — callable constructor
                    auto ctor = std::make_shared<callable::EnumConstructor>(
                        def, vd.name, static_cast<int>(vd.fields.size()));
                    nsMap->set(vd.name,
                        MacValue(std::static_pointer_cast<callable::MacCallable>(ctor)));
                }
            }

            env->define(def->name, MacValue(nsMap));
        }

        MacValue visitArrayExpr(expr::ArrayExpr<MacValue>* expr) override {
            auto arr = std::make_shared<collection::MacArray>();
            for (auto& elem : expr->elements) {
                if (dynamic_cast<expr::SpreadExpr<MacValue>*>(elem.get())) {
                    auto val = evaluate(elem);
                    if (auto* inner = std::get_if<std::shared_ptr<collection::MacArray>>(&val)) {
                        for (auto& e : (*inner)->elements)
                            arr->elements.push_back(e);
                    } else {
                        arr->elements.push_back(val);
                    }
                } else {
                    arr->elements.push_back(evaluate(elem));
                }
            }
            return MacValue(arr);
        }

        MacValue visitMapExpr(expr::MapExpr<MacValue>* expr) override {
            auto map = std::make_shared<collection::MacMap>();
            for (size_t i = 0; i < expr->keys.size(); i++) {
                auto key = std::get<string>(expr->keys[i].lexeme);
                map->set(key, evaluate(expr->values[i]));
            }
            return MacValue(map);
        }

        MacValue visitIndexGetExpr(expr::IndexGet<MacValue>* expr) override {
            MacValue object = evaluate(expr->object);
            MacValue index = evaluate(expr->index);

            if (std::holds_alternative<shared_ptr<collection::MacArray>>(object)) {
                auto arr = std::get<shared_ptr<collection::MacArray>>(object);
                if (!std::holds_alternative<double>(index))
                    throw errors::RuntimeError(expr->bracket, "Array index must be a number.");
                int idx = static_cast<int>(std::get<double>(index));
                if (idx < 0 || idx >= static_cast<int>(arr->elements.size()))
                    throw errors::RuntimeError(expr->bracket, "Array index out of bounds.");
                return arr->elements[idx];
            }
            if (std::holds_alternative<shared_ptr<collection::MacMap>>(object)) {
                auto map = std::get<shared_ptr<collection::MacMap>>(object);
                if (!std::holds_alternative<string>(index))
                    throw errors::RuntimeError(expr->bracket, "Map key must be a string.");
                return map->get(std::get<string>(index));
            }
            throw errors::RuntimeError(expr->bracket, "Only arrays and maps support indexing.");
        }

        MacValue visitIndexSetExpr(expr::IndexSet<MacValue>* expr) override {
            MacValue object = evaluate(expr->object);
            MacValue index = evaluate(expr->index);
            MacValue val = evaluate(expr->value);

            if (std::holds_alternative<shared_ptr<collection::MacArray>>(object)) {
                auto arr = std::get<shared_ptr<collection::MacArray>>(object);
                int idx = static_cast<int>(std::get<double>(index));
                if (idx < 0 || idx >= static_cast<int>(arr->elements.size()))
                    throw errors::RuntimeError(expr->bracket, "Array index out of bounds.");
                arr->elements[idx] = val;
                return val;
            }
            if (std::holds_alternative<shared_ptr<collection::MacMap>>(object)) {
                auto map = std::get<shared_ptr<collection::MacMap>>(object);
                map->set(std::get<string>(index), val);
                return val;
            }
            throw errors::RuntimeError(expr->bracket, "Only arrays and maps support index assignment.");
        }

        MacValue visitLambdaExpr(expr::LambdaExpr<MacValue>* expr) override {
            auto lambda = make_shared<callable::MacLambda>(expr->params, expr->body, env, expr->tailExpr);
            return MacValue(std::static_pointer_cast<callable::MacCallable>(lambda));
        }

        MacValue visitPipeExpr(expr::PipeExpr<MacValue>* expr) override {
            MacValue value = evaluate(expr->value);

            // If right side is a Call expr, prepend the piped value to args
            if (auto* callExpr = dynamic_cast<expr::Call<MacValue>*>(expr->func.get())) {
                MacValue callee = evaluate(callExpr->callee);
                std::vector<MacValue> args;
                args.push_back(value); // prepend piped value
                for (auto& arg : callExpr->arguments) {
                    args.push_back(evaluate(arg));
                }
                if (!std::holds_alternative<shared_ptr<callable::MacCallable>>(callee)) {
                    throw errors::RuntimeError(expr->op, "Pipe target must be callable.");
                }
                auto fn = std::get<shared_ptr<callable::MacCallable>>(callee);
                return fn->call(shared_from_this(), args);
            }

            // Otherwise evaluate as callable and call with the value
            MacValue func = evaluate(expr->func);
            if (!std::holds_alternative<shared_ptr<callable::MacCallable>>(func)) {
                throw errors::RuntimeError(expr->op, "Pipe target must be callable.");
            }
            auto fn = std::get<shared_ptr<callable::MacCallable>>(func);
            return fn->call(shared_from_this(), {value});
        }

        MacValue visitComposeExpr(expr::ComposeExpr<MacValue>* expr) override {
            MacValue left = evaluate(expr->left);
            MacValue right = evaluate(expr->right);
            if (!std::holds_alternative<shared_ptr<callable::MacCallable>>(left) ||
                !std::holds_alternative<shared_ptr<callable::MacCallable>>(right)) {
                throw errors::RuntimeError(expr->op, "Compose (>>) requires two callable values.");
            }
            auto fn1 = std::get<shared_ptr<callable::MacCallable>>(left);
            auto fn2 = std::get<shared_ptr<callable::MacCallable>>(right);
            auto composed = make_shared<callable::ComposedFunction>(fn1, fn2);
            return MacValue(std::static_pointer_cast<callable::MacCallable>(composed));
        }

        // --- Mac v2 syntax visitors ---

        MacValue visitMemeLiteralExpr(expr::MemeLiteralExpr<MacValue>* expr) override {
            auto templateName = std::get<std::string>(expr->templateName.lexeme);

            // Call Template(name) then Meme(template) via the prelude classes
            auto templateClass = env->get(token::Token(token::TokenType::IDENTIFIER,
                token::TokenValue(std::string("Template")), 0));
            auto memeClass = env->get(token::Token(token::TokenType::IDENTIFIER,
                token::TokenValue(std::string("Meme")), 0));

            auto templateFn = std::get<shared_ptr<callable::MacCallable>>(templateClass);
            auto memeFn = std::get<shared_ptr<callable::MacCallable>>(memeClass);

            auto tmpl = templateFn->call(shared_from_this(), {MacValue(templateName)});
            auto meme = memeFn->call(shared_from_this(), {tmpl});

            // Apply text positions by calling .text(position, str) on the meme instance
            auto posTop = env->get(token::Token(token::TokenType::IDENTIFIER,
                token::TokenValue(std::string("Top")), 0));
            auto posBottom = env->get(token::Token(token::TokenType::IDENTIFIER,
                token::TokenValue(std::string("Bottom")), 0));
            auto posCenter = env->get(token::Token(token::TokenType::IDENTIFIER,
                token::TokenValue(std::string("Center")), 0));

            // Collect positioned text entries (text: "..." x: N y: N)
            std::vector<meme::PositionedText> positionedTexts;
            for (size_t ei = 0; ei < expr->entries.size(); ei++) {
                auto key = std::get<std::string>(expr->entries[ei].key.lexeme);

                if (key == "text") {
                    // Positioned text: look ahead for x, y, and optional fontSize
                    auto textVal = evaluate(expr->entries[ei].value);
                    auto content = std::get<std::string>(textVal);
                    int px = 0, py = 0;
                    float fontSizeOverride = 0;
                    while (ei + 1 < expr->entries.size()) {
                        auto nk = std::get<std::string>(expr->entries[ei + 1].key.lexeme);
                        if (nk == "x") {
                            px = static_cast<int>(std::get<double>(evaluate(expr->entries[ei + 1].value)));
                            ei++;
                            continue;
                        }
                        if (nk == "y") {
                            py = static_cast<int>(std::get<double>(evaluate(expr->entries[ei + 1].value)));
                            ei++;
                            continue;
                        }
                        if (nk == "fontSize") {
                            auto fontSizeVal = evaluate(expr->entries[ei + 1].value);
                            if (std::holds_alternative<std::string>(fontSizeVal)) {
                                auto fontSize = std::get<std::string>(fontSizeVal);
                                if (fontSize == "sm") fontSizeOverride = -1;
                                else if (fontSize == "md") fontSizeOverride = -2;
                                else if (fontSize == "lg") fontSizeOverride = -3;
                                else if (fontSize == "xlg") fontSizeOverride = -4;
                            } else if (std::holds_alternative<double>(fontSizeVal)) {
                                fontSizeOverride = static_cast<float>(std::get<double>(fontSizeVal));
                            }
                            ei++;
                            continue;
                        }
                        break;
                    }
                    positionedTexts.push_back({content, px, py, fontSizeOverride});
                    continue;
                }

                if (key == "x" || key == "y" || key == "fontSize") continue; // consumed by text above

                auto textVal = evaluate(expr->entries[ei].value);
                MacValue position;
                if (key == "top") position = posTop;
                else if (key == "bottom") position = posBottom;
                else position = posCenter;

                auto inst = std::get<shared_ptr<instance::MacInstance>>(meme);
                token::Token textTok(token::TokenType::IDENTIFIER,
                    token::TokenValue(std::string("text")), 0);
                auto method = inst->get(textTok);
                auto fn = std::get<shared_ptr<callable::MacCallable>>(method);
                meme = fn->call(shared_from_this(), {position, textVal});
            }

            // Apply style if specified: @template styleName { ... }
            if (expr->styleName.type != token::TokenType::NONE) {
                auto styleNameStr = std::get<std::string>(expr->styleName.lexeme);
                auto styleVal = env->get(expr->styleName);
                if (std::holds_alternative<shared_ptr<collection::MacMap>>(styleVal)) {
                    auto styleMap = std::get<shared_ptr<collection::MacMap>>(styleVal);
                    // Store style on the meme instance for rendering
                    auto inst = std::get<shared_ptr<instance::MacInstance>>(meme);
                    token::Token styleTok(token::TokenType::IDENTIFIER,
                        token::TokenValue(std::string("_style")), 0);
                    inst->set(styleTok, styleVal);
                }
            }

            // Apply size if specified: @template WxH { ... }
            if (expr->width > 0 && expr->height > 0) {
                auto sizeClass = env->get(token::Token(token::TokenType::IDENTIFIER,
                    token::TokenValue(std::string("Size")), 0));
                auto sizeFn = std::get<shared_ptr<callable::MacCallable>>(sizeClass);
                auto size = sizeFn->call(shared_from_this(), {
                    MacValue(static_cast<double>(expr->width)),
                    MacValue(static_cast<double>(expr->height))
                });

                auto inst = std::get<shared_ptr<instance::MacInstance>>(meme);
                token::Token resizeTok(token::TokenType::IDENTIFIER,
                    token::TokenValue(std::string("resize")), 0);
                auto method = inst->get(resizeTok);
                auto fn = std::get<shared_ptr<callable::MacCallable>>(method);
                meme = fn->call(shared_from_this(), {size});
            }

            // Store positioned texts AFTER style/resize (which create new instances)
            if (!positionedTexts.empty()) {
                auto inst = std::get<shared_ptr<instance::MacInstance>>(meme);
                auto arr = std::make_shared<collection::MacArray>();
                for (auto& pt : positionedTexts) {
                    auto map = std::make_shared<collection::MacMap>();
                    map->set("content", MacValue(pt.content));
                    map->set("x", MacValue(static_cast<double>(pt.x)));
                    map->set("y", MacValue(static_cast<double>(pt.y)));
                    if (pt.fontSizeOverride != 0) {
                        if (pt.fontSizeOverride == -1) map->set("fontSize", MacValue(std::string("sm")));
                        else if (pt.fontSizeOverride == -2) map->set("fontSize", MacValue(std::string("md")));
                        else if (pt.fontSizeOverride == -3) map->set("fontSize", MacValue(std::string("lg")));
                        else if (pt.fontSizeOverride == -4) map->set("fontSize", MacValue(std::string("xlg")));
                        else map->set("fontSize", MacValue(static_cast<double>(pt.fontSizeOverride)));
                    }
                    arr->elements.push_back(MacValue(map));
                }
                token::Token ptTok(token::TokenType::IDENTIFIER,
                    token::TokenValue(std::string("positionedTexts")), 0);
                inst->set(ptTok, MacValue(arr));
            }

            return meme;
        }

        MacValue visitSaveExpr(expr::SaveExpr<MacValue>* expr) override {
            // Desugar: expr => "path" becomes save(expr, "path")
            // The global save() function handles all types: Meme instances, Gif, Timeline, MacMap
            auto value = evaluate(expr->value);
            auto pathVal = evaluate(expr->path);
            auto saveFn = env->get(token::Token(token::TokenType::IDENTIFIER,
                token::TokenValue(std::string("save")), 0));
            auto fn = std::get<shared_ptr<callable::MacCallable>>(saveFn);
            return fn->call(shared_from_this(), {value, pathVal});
        }

        // Resolve a cue reference to a bite path, anchoring any failure to the
        // reference token. MacSound throws on a miss rather than returning the
        // unresolved name, so a typo'd bite is an error, not a silent no-audio.
        std::string resolveCuePath(
                const typename expr::GifBlockExpr<MacValue>::Cue& cue) {
            bool quoted = cue.ref.type == token::TokenType::STRING;
            try {
                return meme::MacSound::resolveSound(std::get<std::string>(cue.ref.lexeme), quoted);
            } catch (const std::runtime_error& error) {
                throw errors::RuntimeError(cue.ref, error.what());
            }
        }

        // Length of the bite behind a sound-driven duration, clamped and warned
        // about if it is long enough to blow the frame limit.
        int drivenDuration(const typename expr::GifBlockExpr<MacValue>::Cue& cue) {
            auto path = resolveCuePath(cue);
            try {
                return meme::MacSound::drivenDurationMs(
                    std::get<std::string>(cue.ref.lexeme), path);
            } catch (const std::runtime_error& error) {
                throw errors::RuntimeError(cue.ref, error.what());
            }
        }

        // Hold for a standalone `caption "text"` card that named no duration.
        static constexpr int CAPTION_CARD_MS = 2000;

        // A standalone caption card whose surface is not built yet.
        struct PendingCard {
            std::size_t keyframeIndex;
            std::string text;
            token::Token token;   // the 'caption' keyword, for error anchoring
        };

        // Fill in the placeholder surfaces left by standalone caption cards, now
        // that the rest of the timeline has established a size. The card itself
        // is not hand-rolled: it is @blank at that size with the text as center
        // text, so it picks up the same layout, wrapping and auto-shrink every
        // other meme gets for free.
        void renderCaptionCards(meme::MacTimeline& tl,
                                const std::vector<PendingCard>& cards) {
            if (cards.empty()) return;
            int w = 0, h = 0;
            for (auto& frame : tl.keyframes) {
                if (frame.surface && frame.surface->width > 0) {
                    w = frame.surface->width;
                    h = frame.surface->height;
                    break;
                }
            }
            // A block of nothing but caption cards has no footage to match, so
            // fall back to the square the rest of mac defaults to.
            if (w <= 0 || h <= 0) { w = 480; h = 480; }
            for (auto& card : cards) {
                try {
                    tl.keyframes[card.keyframeIndex].surface =
                        meme::MemeRenderer::renderSurface(
                            meme::MacMeme::resolveTemplate("blank"), "", "", card.text, w, h);
                } catch (const std::runtime_error& error) {
                    throw errors::RuntimeError(card.token, error.what());
                }
            }
        }

        // Sample one `clip "footage.mp4"` entry into keyframes on `tl`.
        //
        // Every sampled frame becomes its own keyframe holding one frame's worth
        // of time, so a clip flows through exactly the same planSteps walk a
        // still does - transitions into and out of it, cue offsets, and --plan
        // all keep working without a second notion of "a frame".
        void addClipEntry(meme::MacTimeline& tl,
                          const typename expr::GifBlockExpr<MacValue>::Entry& entry,
                          std::size_t& sourceFrames,
                          std::size_t& residentBytes) {
            if (!meme::VideoDecoder::isVideoSource(entry.clipPath)) {
                // Checked before resolving: resolveClip goes through
                // MacMeme::resolveTemplate, which consults the built-in template
                // map first, so `clip "dark"` would otherwise quietly resolve to
                // a PNG and fail deeper in with a worse message.
                throw errors::RuntimeError(entry.clipToken,
                    "clip \"" + entry.clipPath + "\" is not a video mac can read. "
                    "Supported: mp4, mov, m4v, webm, mkv, avi.");
            }
            meme::VideoDecoder::SampledClip sampled;
            try {
                auto resolved = meme::VideoDecoder::resolveClip(entry.clipPath);
                // The cap is per BLOCK, not per clip, so it is checked against
                // the running total here rather than left to sample()'s own
                // budget. Doing it the other way round would name the remaining
                // budget as if it were the limit ("limit 1500" for a 9000 cap),
                // which sends the reader looking for a constant that does not
                // exist. sample() keeps its budget as a backstop.
                std::size_t frames = meme::VideoDecoder::frameCount(
                    resolved, entry.trimStartMs, entry.trimEndMs,
                    meme::VideoEncoder::VIDEO_FPS);
                if (sourceFrames + frames > meme::MAX_EDIT_SOURCE_FRAMES) {
                    throw std::runtime_error("clip \"" + entry.clipPath + "\" would sample " +
                        std::to_string(frames) + " frames at " +
                        std::to_string(meme::VideoEncoder::VIDEO_FPS) + "fps, putting this " +
                        "edit block at " + std::to_string(sourceFrames + frames) +
                        " of a " + std::to_string(meme::MAX_EDIT_SOURCE_FRAMES) +
                        " frame limit. Trim it shorter - mac will not silently drop frames.");
                }
                // The frame cap does not bound memory: all sampled frames stay
                // resident (transitions and captioning need random access), so a
                // large-resolution clip within the frame limit can still OOM the
                // host. Bounded here, before decoding, against the same running
                // block total. Errors clearly rather than being OOM-killed.
                std::size_t clipBytes = meme::VideoDecoder::residentBytes(resolved, frames);
                if (clipBytes > 0 &&
                    residentBytes + clipBytes > meme::MAX_EDIT_RESIDENT_BYTES) {
                    throw std::runtime_error("clip \"" + entry.clipPath + "\" would hold " +
                        std::to_string(clipBytes / (1024 * 1024)) + " MB of frames in memory, "
                        "putting this edit block over its " +
                        std::to_string(meme::MAX_EDIT_RESIDENT_BYTES / (1024 * 1024)) +
                        " MB limit. Trim it shorter or use a lower-resolution source.");
                }
                residentBytes += clipBytes;
                sampled = meme::VideoDecoder::sample(
                    resolved, entry.trimStartMs, entry.trimEndMs,
                    meme::VideoEncoder::VIDEO_FPS, frames);
            } catch (const std::runtime_error& error) {
                throw errors::RuntimeError(entry.clipToken, error.what());
            }
            sourceFrames += sampled.frames.size();

            // Captions are burned in before the frames become keyframes, so a
            // transition crossfading out of a captioned clip crossfades the
            // caption with it rather than popping it off a frame early.
            if (!entry.caption.empty()) {
                meme::MemeRenderer::captionFrames(sampled.frames, entry.caption);
            }

            for (std::size_t i = 0; i < sampled.frames.size(); i++) {
                tl.addKeyframe(sampled.frames[i]);
                tl.addHold(meme::MacTimeline::clipFrameHoldMs(
                    i, meme::VideoEncoder::VIDEO_FPS));
                if (i == 0) {
                    // Both the clip's own audio and an explicit `sound` ride the
                    // ordinary frame-cue mechanism anchored to the clip's FIRST
                    // keyframe. That is the whole point: resolvedCues() derives
                    // the offset by walking planSteps, so the audio lands where
                    // the picture does even when an earlier transition quantized
                    // to 15fps and shortened the timeline ahead of it. Computing
                    // "clip start = sum of declared durations" would drift.
                    if (!sampled.audioPath.empty()) tl.addFrameCue(sampled.audioPath);
                    if (entry.cue) tl.addFrameCue(resolveCuePath(*entry.cue));
                }
            }
        }

        MacValue visitGifBlockExpr(expr::GifBlockExpr<MacValue>* expr) override {
            // Any transition OR any cue routes through MacTimeline: MacGif stores
            // only {surface, durationMs}, so cues on that path would be silently
            // dropped. A cue-only timeline emits one frame per keyframe, exactly
            // as MacGif::save would. An edit block is unconditionally a timeline:
            // a clip carries its own audio as a cue, which MacGif would drop.
            bool needsTimeline = expr->isEdit;
            for (auto& entry : expr->entries) {
                if (entry.transition || entry.cue) { needsTimeline = true; break; }
            }

            if (needsTimeline) {
                auto rawTl = std::make_shared<meme::MacTimeline>();
                // A clip samples at the full 30fps, so its source frames are its
                // output frames and 500 would cap one clip at 16 seconds.
                if (expr->isEdit) rawTl->maxSourceFrames = meme::MAX_EDIT_SOURCE_FRAMES;
                std::size_t clipFrames = 0;
                std::size_t clipBytes = 0;
                // A standalone caption card has no size of its own. It is sized
                // to the footage it sits between, which is not known until every
                // clip and still has been placed - so the card keyframes are
                // filled in after the loop.
                std::vector<PendingCard> pendingCards;
                for (auto& entry : expr->entries) {
                    if (!entry.clipPath.empty()) {
                        addClipEntry(*rawTl, entry, clipFrames, clipBytes);
                    } else if (!entry.meme) {
                        rawTl->addKeyframe(std::make_shared<meme::RenderSurface>());
                        pendingCards.push_back({rawTl->keyframes.size() - 1,
                                                entry.caption, entry.captionToken});
                        int holdMs = static_cast<int>(entry.durationMs);
                        if (entry.durationCue) holdMs = drivenDuration(*entry.durationCue);
                        rawTl->addHold(holdMs > 0 ? holdMs : CAPTION_CARD_MS);
                        if (entry.cue) rawTl->addFrameCue(resolveCuePath(*entry.cue));
                    } else {
                        auto meme = evaluate(entry.meme);
                        // A sound-driven hold is known before rendering: probe the
                        // bite and use its length.
                        int holdMs = static_cast<int>(entry.durationMs);
                        if (entry.durationCue) {
                            holdMs = drivenDuration(*entry.durationCue);
                        }
                        rawTl->addKeyframe(callable::getRenderSurface(meme));
                        rawTl->addHold(holdMs);
                        if (entry.cue) rawTl->addFrameCue(resolveCuePath(*entry.cue));
                    }
                    if (entry.transition) {
                        std::string easing = entry.transition->easing.empty()
                            ? "linear" : entry.transition->easing;
                        int transMs = static_cast<int>(entry.transition->durationMs);
                        if (entry.transition->durationCue) {
                            transMs = drivenDuration(*entry.transition->durationCue);
                        }
                        // Attaches to the last keyframe added, which for a clip
                        // is its final frame - so the transition runs from the
                        // end of the clip into whatever follows.
                        rawTl->setTransition(transMs, entry.transition->type, easing);
                        if (entry.transition->cue) {
                            rawTl->addTransitionCue(resolveCuePath(*entry.transition->cue));
                        }
                    }
                }
                renderCaptionCards(*rawTl, pendingCards);
                if (expr->loop) rawTl->setLoop(0);

                auto gifClass = env->get(token::Token(token::TokenType::IDENTIFIER,
                    token::TokenValue(std::string("Gif")), 0));
                auto gifFn = std::get<shared_ptr<callable::MacCallable>>(gifClass);
                auto gif = gifFn->call(shared_from_this(), {});
                auto inst = std::get<shared_ptr<instance::MacInstance>>(gif);
                token::Token tlTok(token::TokenType::IDENTIFIER,
                    token::TokenValue(std::string("_tl")), 0);
                inst->set(tlTok, MacValue(rawTl));
                token::Token tlFcTok(token::TokenType::IDENTIFIER,
                    token::TokenValue(std::string("frameCount")), 0);
                // Keyframes, not entries: one clip entry is hundreds of frames,
                // so reporting the entry count would be a lie on an edit block.
                inst->set(tlFcTok, MacValue(static_cast<double>(rawTl->keyframes.size())));
                return gif;
            }

            auto rawGif = std::make_shared<meme::MacGif>();
            try {
                for (auto& entry : expr->entries) {
                    // Unreachable for clip entries and caption cards: both only
                    // occur in an edit block, and isEdit forces the timeline path
                    // above. Kept because `meme` is nullable and MacGif has no
                    // way to represent either one.
                    if (!entry.meme) continue;
                    auto meme = evaluate(entry.meme);
                    int durationMs = static_cast<int>(entry.durationMs);
                    rawGif->addFrame(callable::getRenderSurface(meme), durationMs);
                }
            } catch (const std::runtime_error& error) {
                throw errors::RuntimeError(expr->keyword, error.what());
            }

            auto gifClass = env->get(token::Token(token::TokenType::IDENTIFIER,
                token::TokenValue(std::string("Gif")), 0));
            auto gifFn = std::get<shared_ptr<callable::MacCallable>>(gifClass);
            auto gif = gifFn->call(shared_from_this(), {});
            auto inst = std::get<shared_ptr<instance::MacInstance>>(gif);
            token::Token gifTok(token::TokenType::IDENTIFIER,
                token::TokenValue(std::string("_gif")), 0);
            inst->set(gifTok, MacValue(rawGif));
            token::Token fcTok(token::TokenType::IDENTIFIER,
                token::TokenValue(std::string("frameCount")), 0);
            inst->set(fcTok, MacValue(static_cast<double>(expr->entries.size())));
            return gif;
        }

        MacValue visitMatchExpr(expr::MatchExpr<MacValue>* expr) override {
            auto subject = evaluate(expr->subject);

            for (auto& arm : expr->arms) {
                if (!arm.pattern) {
                    // Wildcard — always matches
                    return evaluate(arm.result);
                }

                // Enum variant matching
                if (std::holds_alternative<shared_ptr<enumeration::MacEnum>>(subject)) {
                    auto subEnum = std::get<shared_ptr<enumeration::MacEnum>>(subject);
                    auto patternVal = evaluate(arm.pattern);

                    // Simple variant match (pattern is a MacEnum)
                    if (std::holds_alternative<shared_ptr<enumeration::MacEnum>>(patternVal)) {
                        auto patEnum = std::get<shared_ptr<enumeration::MacEnum>>(patternVal);
                        if (subEnum->def->name == patEnum->def->name &&
                            subEnum->tag == patEnum->tag) {
                            return evaluate(arm.result);
                        }
                        continue;
                    }

                    // Data variant match (pattern is an EnumConstructor callable)
                    if (std::holds_alternative<shared_ptr<callable::MacCallable>>(patternVal)) {
                        auto fn = std::get<shared_ptr<callable::MacCallable>>(patternVal);
                        auto ctor = dynamic_cast<callable::EnumConstructor*>(fn.get());
                        if (ctor && subEnum->def->name == ctor->def->name &&
                            subEnum->tag == ctor->variant) {
                            // Bind fields in globals (resolver doesn't know about
                            // these bindings, so lookUpVariable falls back to globals)
                            for (size_t i = 0; i < arm.bindings.size() &&
                                 i < subEnum->fieldValues.size(); i++) {
                                globals->define(std::get<std::string>(arm.bindings[i].lexeme),
                                                subEnum->fieldValues[i]);
                            }
                            auto result = evaluate(arm.result);
                            return result;
                        }
                        continue;
                    }

                    // Fall through: try regular equality match for non-enum patterns
                    if (isEqual(subject, patternVal)) {
                        return evaluate(arm.result);
                    }
                    continue;
                }

                // Non-enum: regular equality matching
                auto pattern = evaluate(arm.pattern);
                if (isEqual(subject, pattern)) {
                    return evaluate(arm.result);
                }
            }

            return std::monostate{}; // no match, return nil
        }

        MacValue visitSpreadExpr(expr::SpreadExpr<MacValue>* expr) override {
            return evaluate(expr->expr);
        }

        MacValue visitGridBlockExpr(expr::GridBlockExpr<MacValue>* expr) override {
            auto arr = std::make_shared<collection::MacArray>();
            for (auto& e : expr->entries) {
                if (dynamic_cast<expr::SpreadExpr<MacValue>*>(e.get())) {
                    auto val = evaluate(e);
                    if (auto* inner = std::get_if<std::shared_ptr<collection::MacArray>>(&val)) {
                        for (auto& elem : (*inner)->elements)
                            arr->elements.push_back(elem);
                    } else {
                        arr->elements.push_back(val);
                    }
                } else {
                    arr->elements.push_back(evaluate(e));
                }
            }

            int cols = expr->cols;
            int rows = expr->rows;

            if (cols == -1) {
                int items = static_cast<int>(arr->elements.size());
                if (items > 0 && std::holds_alternative<std::shared_ptr<collection::MacArray>>(arr->elements[0])) {
                    rows = items;
                    auto& firstRow = std::get<std::shared_ptr<collection::MacArray>>(arr->elements[0]);
                    cols = static_cast<int>(firstRow->elements.size());
                    auto flat = std::make_shared<collection::MacArray>();
                    for (auto& rowVal : arr->elements) {
                        if (auto* rowArr = std::get_if<std::shared_ptr<collection::MacArray>>(&rowVal)) {
                            for (auto& elem : (*rowArr)->elements)
                                flat->elements.push_back(elem);
                        } else {
                            flat->elements.push_back(rowVal);
                        }
                    }
                    arr = flat;
                } else {
                    cols = items;
                    rows = 1;
                }
            }

            int slots = cols * rows;
            int items = static_cast<int>(arr->elements.size());
            if (items > slots) {
                std::cerr << "grid " << cols << "x" << rows
                          << ": " << items << " items, " << slots
                          << " slots - last " << (items - slots) << " truncated" << std::endl;
            } else if (items < slots) {
                std::cerr << "grid " << cols << "x" << rows
                          << ": " << items << " items, " << slots
                          << " slots - " << (slots - items) << " filled with blank" << std::endl;
            }

            auto toGridFn = env->get(token::Token(token::TokenType::IDENTIFIER,
                token::TokenValue(std::string("toGrid")), 0));
            auto fn = std::get<shared_ptr<callable::MacCallable>>(toGridFn);
            return fn->call(shared_from_this(), {
                MacValue(arr),
                MacValue(static_cast<double>(cols)),
                MacValue(static_cast<double>(rows))
            });
        }

        // --- Public API ---

        void resolve(expr::Expr<MacValue>* expr, int depth) {
            locals[expr] = depth;
        }

        void interpret(const std::vector<shared_ptr<stmt::Stmt<MacValue>>>& statements) {
            try {
                for (auto& statement : statements) {
                    execute(statement);
                }
            } catch (const errors::RuntimeError& error) {
                std::cerr << error.what() << std::endl;
                hadError = true;
            } catch (const std::bad_variant_access&) {
                std::cerr << "Runtime Error: Type mismatch - operation applied to wrong value type." << std::endl;
                hadError = true;
            } catch (const std::out_of_range&) {
                std::cerr << "Runtime Error: Index out of range." << std::endl;
                hadError = true;
            } catch (const std::runtime_error& e) {
                std::cerr << "Runtime Error: " << e.what() << std::endl;
                hadError = true;
            } catch (const std::exception& e) {
                std::cerr << "Internal Error: " << e.what() << std::endl;
                hadError = true;
            }
        }

        MacValue executeBlock(const std::vector<shared_ptr<stmt::Stmt<MacValue>>>& statements,
                          shared_ptr<environment::Environment> blockEnv,
                          shared_ptr<expr::Expr<MacValue>> tailExpr = nullptr) {
            auto previousEnv = env;
            MacValue result = std::monostate{};
            try {
                env = blockEnv;
                for (auto& statement : statements) {
                    execute(statement);
                }
                if (tailExpr) {
                    result = evaluate(tailExpr);
                }
                env = previousEnv;
            } catch (...) {
                env = previousEnv;
                throw;
            }
            return result;
        }

        string stringify(const MacValue& value) {
            if (std::holds_alternative<monostate>(value)) return "nil";
            if (std::holds_alternative<bool>(value)) {
                return std::get<bool>(value) ? "true" : "false";
            }
            if (std::holds_alternative<double>(value)) {
                std::ostringstream ss;
                ss << std::get<double>(value);
                return ss.str();
            }
            if (std::holds_alternative<shared_ptr<callable::MacCallable>>(value)) {
                return std::get<shared_ptr<callable::MacCallable>>(value)->toString();
            }
            if (std::holds_alternative<shared_ptr<instance::MacInstance>>(value)) {
                return std::get<shared_ptr<instance::MacInstance>>(value)->toString();
            }
            if (std::holds_alternative<shared_ptr<collection::MacArray>>(value)) {
                auto arr = std::get<shared_ptr<collection::MacArray>>(value);
                std::ostringstream ss;
                ss << "[";
                for (size_t i = 0; i < arr->elements.size(); i++) {
                    if (i > 0) ss << ", ";
                    ss << stringify(arr->elements[i]);
                }
                ss << "]";
                return ss.str();
            }
            if (std::holds_alternative<shared_ptr<collection::MacMap>>(value)) {
                auto map = std::get<shared_ptr<collection::MacMap>>(value);
                std::ostringstream ss;
                ss << "{";
                for (size_t i = 0; i < map->entries.size(); i++) {
                    if (i > 0) ss << ", ";
                    ss << map->entries[i].first << ": " << stringify(map->entries[i].second);
                }
                ss << "}";
                return ss.str();
            }
            if (std::holds_alternative<shared_ptr<meme::RenderSurface>>(value)) {
                return std::get<shared_ptr<meme::RenderSurface>>(value)->toString();
            }
            if (std::holds_alternative<shared_ptr<meme::MacMeme>>(value)) {
                return std::get<shared_ptr<meme::MacMeme>>(value)->toString();
            }
            if (std::holds_alternative<shared_ptr<meme::MacGif>>(value)) {
                return std::get<shared_ptr<meme::MacGif>>(value)->toString();
            }
            if (std::holds_alternative<shared_ptr<meme::MacTimeline>>(value)) {
                return std::get<shared_ptr<meme::MacTimeline>>(value)->toString();
            }
            if (std::holds_alternative<shared_ptr<enumeration::MacEnum>>(value)) {
                auto e = std::get<shared_ptr<enumeration::MacEnum>>(value);
                std::ostringstream ss;
                ss << e->tag;
                if (!e->fieldValues.empty()) {
                    ss << "(";
                    for (size_t i = 0; i < e->fieldValues.size(); i++) {
                        if (i > 0) ss << ", ";
                        ss << stringify(e->fieldValues[i]);
                    }
                    ss << ")";
                }
                return ss.str();
            }
            return std::get<string>(value);
        }

    private:
        shared_ptr<environment::Environment> globals;
        shared_ptr<environment::Environment> env;
        std::unordered_map<expr::Expr<MacValue>*, int> locals;

        MacValue evaluate(shared_ptr<expr::Expr<MacValue>> expr) {
            return expr->visit(shared_from_this());
        }

        void execute(shared_ptr<stmt::Stmt<MacValue>> stmt) {
            stmt->accept(shared_from_this());
        }

        bool isTruthy(const MacValue& value) {
            if (std::holds_alternative<monostate>(value)) return false;
            if (std::holds_alternative<bool>(value)) return std::get<bool>(value);
            return true;
        }

        bool isEqual(const MacValue& a, const MacValue& b) {
            // Custom equality for enum values (compare by def name + tag + fields)
            if (std::holds_alternative<shared_ptr<enumeration::MacEnum>>(a) &&
                std::holds_alternative<shared_ptr<enumeration::MacEnum>>(b)) {
                auto ea = std::get<shared_ptr<enumeration::MacEnum>>(a);
                auto eb = std::get<shared_ptr<enumeration::MacEnum>>(b);
                if (ea->def->name != eb->def->name) return false;
                if (ea->tag != eb->tag) return false;
                if (ea->fieldValues.size() != eb->fieldValues.size()) return false;
                for (size_t i = 0; i < ea->fieldValues.size(); i++) {
                    if (!isEqual(ea->fieldValues[i], eb->fieldValues[i])) return false;
                }
                return true;
            }
            return a == b;
        }

        void checkNumberOperand(const token::Token& op, const MacValue& operand) {
            if (std::holds_alternative<double>(operand)) return;
            throw errors::RuntimeError(op, "Operand must be a number.");
        }

        void checkNumberOperands(const token::Token& op, const MacValue& left, const MacValue& right) {
            if (std::holds_alternative<double>(left) && std::holds_alternative<double>(right)) return;
            throw errors::RuntimeError(op, "Operands must be numbers.");
        }

        MacValue lookUpVariable(const token::Token& name, expr::Expr<MacValue>* expr) {
            auto it = locals.find(expr);
            if (it != locals.end()) {
                return env->getAt(it->second, std::get<string>(name.lexeme));
            } else {
                return globals->get(name);
            }
        }
    };

} // namespace interpreter

// MacFunction::call implementation — needs full Interpreter definition
inline value::MacValue callable::MacFunction::call(
    std::shared_ptr<interpreter::Interpreter> interpreter,
    std::vector<value::MacValue> arguments)
{
    auto funcEnv = std::make_shared<environment::Environment>(closure);
    for (size_t i = 0; i < declaration->params.size(); i++) {
        funcEnv->define(std::get<std::string>(declaration->params[i].lexeme), arguments[i]);
    }

    try {
        auto tailResult = interpreter->executeBlock(declaration->body, funcEnv,
            declaration->tailExpr);
        return tailResult; // implicit return from tail expression (or nil)
    } catch (const errors::Return& returnValue) {
        return returnValue.returnValue;
    }
}

// MacLambda::call implementation
inline value::MacValue callable::MacLambda::call(
    std::shared_ptr<interpreter::Interpreter> interpreter,
    std::vector<value::MacValue> arguments)
{
    auto funcEnv = std::make_shared<environment::Environment>(closure);
    for (size_t i = 0; i < params.size(); i++) {
        funcEnv->define(std::get<std::string>(params[i].lexeme), arguments[i]);
    }

    try {
        auto tailResult = interpreter->executeBlock(body, funcEnv, tailExpr);
        return tailResult;
    } catch (const errors::Return& returnValue) {
        return returnValue.returnValue;
    }
}

#endif // INTERPRETER_H
