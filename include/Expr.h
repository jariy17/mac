#ifndef EXPR_H
#define EXPR_H

#include <memory>               // shared_ptr
#include <string>               // string
#include <vector>               // vector (argument lists, array elements)
#include "Token.h"              // token::Token (operator/identifier tokens)

using std::shared_ptr;
using std::string;
using token::Token;

// Forward declare for LambdaExpr
namespace stmt {
    template <typename T> class Stmt;
}

namespace expr {

    template <typename T>
    class Visitor;

    template <typename T>
    class Expr {
    public:
        virtual T visit(shared_ptr<Visitor<T>> visitor) = 0;
        virtual ~Expr() = default;
    };

    template <typename T>
    class Binary : public Expr<T> {
    public:
        Binary(shared_ptr<Expr<T>> left, Token operatorToken, shared_ptr<Expr<T>> right)
            : left(left), operatorToken(operatorToken), right(right) {}

        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitBinaryExpr(this);
        }

        shared_ptr<Expr<T>> left;
        Token operatorToken;
        shared_ptr<Expr<T>> right;
    };

    template <typename T>
    class Unary : public Expr<T> {
    public:
        Unary(Token operatorToken, shared_ptr<Expr<T>> right)
            : operatorToken(operatorToken), right(right) {}

        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitUnaryExpr(this);
        }

        Token operatorToken;
        shared_ptr<Expr<T>> right;
    };

    template <typename T>
    class Literal : public Expr<T> {
    public:
        using LiteralValue = token::TokenValue;

        Literal(LiteralValue value) : value(value) {}

        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitLiteralExpr(this);
        }

        LiteralValue value;

        string toString() {
            if (std::holds_alternative<double>(value)) {
                return std::to_string(std::get<double>(value));
            } else if (std::holds_alternative<string>(value)) {
                return std::get<string>(value);
            } else if (std::holds_alternative<bool>(value)) {
                return std::get<bool>(value) ? "true" : "false";
            } else {
                return "nil";
            }
        }
    };

    template <typename T>
    class Variable : public Expr<T> {
    public:
        Variable(Token name) : name(name) {}

        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitVariableExpr(this);
        }

        Token name;
    };

    template <typename T>
    class Grouping : public Expr<T> {
    public:
        Grouping(shared_ptr<Expr<T>> expression) : expression(expression) {}

        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitGroupingExpr(this);
        }

        shared_ptr<Expr<T>> expression;
    };

    template <typename T>
    class Logical : public Expr<T> {
    public:
        Logical(shared_ptr<Expr<T>> left, Token operatorToken, shared_ptr<Expr<T>> right)
            : left(left), operatorToken(operatorToken), right(right) {}

        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitLogicalExpr(this);
        }

        shared_ptr<Expr<T>> left;
        Token operatorToken;
        shared_ptr<Expr<T>> right;
    };

    template <typename T>
    class Call : public Expr<T> {
    public:
        Call(shared_ptr<Expr<T>> callee, Token paren, std::vector<shared_ptr<Expr<T>>> arguments)
            : callee(callee), paren(paren), arguments(arguments) {}

        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitCallExpr(this);
        }

        shared_ptr<Expr<T>> callee;
        Token paren;
        std::vector<shared_ptr<Expr<T>>> arguments;
    };

    template <typename T>
    class Assign : public Expr<T> {
    public:
        Assign(Token name, shared_ptr<Expr<T>> value)
            : name(name), value(value) {}

        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitAssignExpr(this);
        }

        Token name;
        shared_ptr<Expr<T>> value;
    };

    template <typename T>
    class Get : public Expr<T> {
    public:
        Get(shared_ptr<Expr<T>> object, Token name)
            : object(object), name(name) {}

        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitGetExpr(this);
        }

        shared_ptr<Expr<T>> object;
        Token name;
    };

    template <typename T>
    class Set : public Expr<T> {
    public:
        Set(shared_ptr<Expr<T>> object, Token name, shared_ptr<Expr<T>> value)
            : object(object), name(name), value(value) {}

        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitSetExpr(this);
        }

        shared_ptr<Expr<T>> object;
        Token name;
        shared_ptr<Expr<T>> value;
    };

    template <typename T>
    class This : public Expr<T> {
    public:
        This(Token keyword) : keyword(keyword) {}

        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitThisExpr(this);
        }

        Token keyword;
    };

    template <typename T>
    class Super : public Expr<T> {
    public:
        Super(Token keyword, Token method) : keyword(keyword), method(method) {}

        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitSuperExpr(this);
        }

        Token keyword;
        Token method;
    };

    template <typename T>
    class ArrayExpr : public Expr<T> {
    public:
        ArrayExpr(Token bracket, std::vector<shared_ptr<Expr<T>>> elements)
            : bracket(bracket), elements(elements) {}
        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitArrayExpr(this);
        }
        Token bracket;
        std::vector<shared_ptr<Expr<T>>> elements;
    };

    template <typename T>
    class MapExpr : public Expr<T> {
    public:
        MapExpr(Token brace, std::vector<Token> keys, std::vector<shared_ptr<Expr<T>>> values)
            : brace(brace), keys(keys), values(values) {}
        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitMapExpr(this);
        }
        Token brace;
        std::vector<Token> keys;
        std::vector<shared_ptr<Expr<T>>> values;
    };

    template <typename T>
    class IndexGet : public Expr<T> {
    public:
        IndexGet(shared_ptr<Expr<T>> object, Token bracket, shared_ptr<Expr<T>> index)
            : object(object), bracket(bracket), index(index) {}
        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitIndexGetExpr(this);
        }
        shared_ptr<Expr<T>> object;
        Token bracket;
        shared_ptr<Expr<T>> index;
    };

    template <typename T>
    class IndexSet : public Expr<T> {
    public:
        IndexSet(shared_ptr<Expr<T>> object, Token bracket, shared_ptr<Expr<T>> index, shared_ptr<Expr<T>> value)
            : object(object), bracket(bracket), index(index), value(value) {}
        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitIndexSetExpr(this);
        }
        shared_ptr<Expr<T>> object;
        Token bracket;
        shared_ptr<Expr<T>> index;
        shared_ptr<Expr<T>> value;
    };

    template <typename T>
    class LambdaExpr : public Expr<T> {
    public:
        LambdaExpr(Token funKeyword, std::vector<Token> params,
                   std::vector<shared_ptr<stmt::Stmt<T>>> body,
                   shared_ptr<Expr<T>> tailExpr = nullptr)
            : funKeyword(funKeyword), params(params), body(body), tailExpr(std::move(tailExpr)) {}
        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitLambdaExpr(this);
        }
        Token funKeyword;
        std::vector<Token> params;
        std::vector<shared_ptr<stmt::Stmt<T>>> body;
        shared_ptr<Expr<T>> tailExpr;
    };

    template <typename T>
    class PipeExpr : public Expr<T> {
    public:
        PipeExpr(shared_ptr<Expr<T>> value, Token op, shared_ptr<Expr<T>> func)
            : value(value), op(op), func(func) {}
        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitPipeExpr(this);
        }
        shared_ptr<Expr<T>> value;
        Token op;
        shared_ptr<Expr<T>> func;
    };

    template <typename T>
    class ComposeExpr : public Expr<T> {
    public:
        ComposeExpr(shared_ptr<Expr<T>> left, Token op, shared_ptr<Expr<T>> right)
            : left(left), op(op), right(right) {}
        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitComposeExpr(this);
        }
        shared_ptr<Expr<T>> left;
        Token op;
        shared_ptr<Expr<T>> right;
    };

    // --- Mac v2 syntax nodes ---

    // @template [WxH] [styleName] { top: "...", bottom: "..." } or @template "one-liner"
    template <typename T>
    class MemeLiteralExpr : public Expr<T> {
    public:
        struct TextEntry { Token key; shared_ptr<Expr<T>> value; };
        MemeLiteralExpr(Token templateName, std::vector<TextEntry> entries, bool oneLiner,
                        int width = 0, int height = 0, Token styleName = Token())
            : templateName(templateName), entries(std::move(entries)),
              oneLiner(oneLiner), width(width), height(height), styleName(styleName) {}
        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitMemeLiteralExpr(this);
        }
        Token templateName;
        std::vector<TextEntry> entries;
        bool oneLiner;
        int width, height;
        Token styleName; // empty if no style
    };

    // expr => "path"
    template <typename T>
    class SaveExpr : public Expr<T> {
    public:
        SaveExpr(shared_ptr<Expr<T>> value, Token op, shared_ptr<Expr<T>> path)
            : value(value), op(op), path(path) {}
        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitSaveExpr(this);
        }
        shared_ptr<Expr<T>> value;
        Token op;
        shared_ptr<Expr<T>> path;
    };

    // gif [loop] { @tmpl "text" : 400ms, ... }
    // Supports optional --- transition --- syntax between entries
    template <typename T>
    class GifBlockExpr : public Expr<T> {
    public:
        // A sound cue: `sound whoosh`, `sound acme.jingle`, or `sound "a.wav"`.
        // The reference stays a Token so the interpreter can anchor a
        // RuntimeError to it and the analyzer can emit a semantic token.
        struct Cue {
            Token soundKeyword;   // the contextual 'sound' identifier
            Token ref;            // STRING for a quoted path, IDENTIFIER otherwise
        };
        struct Transition {
            std::string type;
            double durationMs;
            std::string easing;
            std::shared_ptr<Cue> cue;         // nullptr if none
            std::shared_ptr<Cue> durationCue; // set by '--- crossfade sound whoosh ---'
        };
        struct Entry {
            shared_ptr<Expr<T>> meme;   // null on a clip entry or a caption card
            double durationMs = 0;      // initialized so a default-constructed Entry is safe
            std::shared_ptr<Transition> transition; // transition to NEXT frame, nullptr if none
            std::shared_ptr<Cue> cue;         // nullptr if none
            // ': sound narration.wav' - the bite whose length is the hold. Usually
            // the same Cue as `cue`; ': sound narration sound ding' splits them.
            std::shared_ptr<Cue> durationCue;
            // --- edit-block fields. Every Entry is default-constructed and
            // field-assigned in Parser::gifBlock, so adding a field here needs
            // no change at the construction sites. ---
            // 'clip "footage.mp4"' - non-empty only on a clip entry, where
            // `meme` is null. A null `meme` with an empty clipPath is a
            // standalone 'caption' text card.
            std::string clipPath;
            Token clipToken;          // the contextual 'clip' identifier, for error anchoring
            double trimStartMs = 0;   // 0 = from the first frame of the footage
            double trimEndMs = -1;    // -1 = through the last frame
            std::string caption;      // drawn onto every sampled frame of this entry
            Token captionToken;       // the contextual 'caption' identifier
        };
        GifBlockExpr(Token keyword, bool loop, std::vector<Entry> entries,
                     Token loopToken = Token(), bool isEdit = false)
            : keyword(keyword), loop(loop), entries(std::move(entries)),
              loopToken(loopToken), isEdit(isEdit) {}
        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitGifBlockExpr(this);
        }
        Token keyword;
        bool loop;
        std::vector<Entry> entries;
        Token loopToken;
        // An 'edit' block, not a 'gif' block: clip entries are allowed and the
        // source-frame cap is MAX_EDIT_SOURCE_FRAMES rather than MAX_GIF_FRAMES.
        bool isEdit;
    };

    // match expr { pattern -> result, ... }
    template <typename T>
    class MatchExpr : public Expr<T> {
    public:
        struct Arm {
            shared_ptr<Expr<T>> pattern;       // nullptr for wildcard _
            std::vector<Token> bindings;        // field variable names for enum destructuring
            shared_ptr<Expr<T>> result;
        };
        MatchExpr(Token keyword, shared_ptr<Expr<T>> subject, std::vector<Arm> arms)
            : keyword(keyword), subject(std::move(subject)), arms(std::move(arms)) {}
        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitMatchExpr(this);
        }
        Token keyword;
        shared_ptr<Expr<T>> subject;
        std::vector<Arm> arms;
    };

    // ...expr (spread into grid)
    template <typename T>
    class SpreadExpr : public Expr<T> {
    public:
        SpreadExpr(Token op, shared_ptr<Expr<T>> expr)
            : op(op), expr(std::move(expr)) {}
        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitSpreadExpr(this);
        }
        Token op;
        shared_ptr<Expr<T>> expr;
    };

    // grid NxM { entries }
    template <typename T>
    class GridBlockExpr : public Expr<T> {
    public:
        GridBlockExpr(Token keyword, int cols, int rows, std::vector<shared_ptr<Expr<T>>> entries)
            : keyword(keyword), cols(cols), rows(rows), entries(std::move(entries)) {}
        T visit(shared_ptr<Visitor<T>> visitor) override {
            return visitor->visitGridBlockExpr(this);
        }
        Token keyword;
        int cols, rows;
        std::vector<shared_ptr<Expr<T>>> entries;
    };

    template <typename T>
    class Visitor {
    public:
        virtual T visitBinaryExpr(Binary<T>* expr) = 0;
        virtual T visitUnaryExpr(Unary<T>* expr) = 0;
        virtual T visitLiteralExpr(Literal<T>* expr) = 0;
        virtual T visitVariableExpr(Variable<T>* expr) = 0;
        virtual T visitGroupingExpr(Grouping<T>* expr) = 0;
        virtual T visitLogicalExpr(Logical<T>* expr) = 0;
        virtual T visitCallExpr(Call<T>* expr) = 0;
        virtual T visitAssignExpr(Assign<T>* expr) = 0;
        virtual T visitGetExpr(Get<T>* expr) = 0;
        virtual T visitSetExpr(Set<T>* expr) = 0;
        virtual T visitThisExpr(This<T>* expr) = 0;
        virtual T visitSuperExpr(Super<T>* expr) = 0;
        virtual T visitArrayExpr(ArrayExpr<T>* expr) = 0;
        virtual T visitMapExpr(MapExpr<T>* expr) = 0;
        virtual T visitIndexGetExpr(IndexGet<T>* expr) = 0;
        virtual T visitIndexSetExpr(IndexSet<T>* expr) = 0;
        virtual T visitLambdaExpr(LambdaExpr<T>* expr) = 0;
        virtual T visitPipeExpr(PipeExpr<T>* expr) = 0;
        virtual T visitComposeExpr(ComposeExpr<T>* expr) = 0;
        virtual T visitMemeLiteralExpr(MemeLiteralExpr<T>* expr) = 0;
        virtual T visitSaveExpr(SaveExpr<T>* expr) = 0;
        virtual T visitGifBlockExpr(GifBlockExpr<T>* expr) = 0;
        virtual T visitGridBlockExpr(GridBlockExpr<T>* expr) = 0;
        virtual T visitSpreadExpr(SpreadExpr<T>* expr) = 0;
        virtual T visitMatchExpr(MatchExpr<T>* expr) = 0;
        virtual ~Visitor() = default;
    };
}

#endif // EXPR_H