#pragma once

#include "lexer.hpp"
#include "registry.hpp"
#include "types.hpp"
#include <cstddef>
#include <functional>
#include <iostream>

class ASTException : public std::exception {
    public:
        /** Constructor (C strings).
        *  @param message C-style string error message.
        *                 The string contents are copied upon construction.
        *                 Hence, responsibility for deleting the char* lies
        *                 with the caller. 
        */
        explicit ASTException(const char* message)
            : msg_(message) {}

        /** Constructor (C++ STL strings).
        *  @param message The error message.
        */
        explicit ASTException(const std::string& message)
            : msg_(message) {}

        /** Destructor.
        * Virtual to allow for subclassing.
        */
        virtual ~ASTException() noexcept {}

        /** Returns a pointer to the (constant) error description.
        *  @return A pointer to a const char*. The underlying memory
        *          is in posession of the Exception object. Callers must
        *          not attempt to free the memory.
        */
        virtual const char* what() const noexcept {
            return msg_.c_str();
        }

    protected:
        /** Error message.
        */
        std::string msg_;
};



class AST {
    private:
        std::vector<std::string> extract(const std::vector<Token>& tokens) {
            std::vector<std::string> out(tokens.size());
            size_t i = 0;
            for (auto& t : tokens) {
                out[i++] = t.text;
            }
            return out;
        }

        bool checkRegistry(const std::string& par, const std::string& child) {
            if (par == "root") {
                if (REGISTRY.find(child) == REGISTRY.end()) return false;
            } else{
                auto& par_map = REGISTRY.at(par);
                if (par_map.find(child) == par_map.end()) return false;
            }

            return true;
        }

    public:
        struct Block root{"root"};
        std::string cfg_path;

        AST(const std::string& fPath) : cfg_path(std::move(fPath)) {};

        void build() {
            Lexer lex(this->cfg_path);

            std::function<void(struct Block&)> walk = [&] (struct Block& currb) {
                Token t = lex.next();
                if (t.type == Tok::RBrace) return;
                if (t.type == Tok::End) {
                    if (currb.name != "root") throw ASTException("unclosed blocks in config");
                    else return;
                }
                
                std::vector<Token> args;
                while(true) {
                    if (t.type == Tok::LBrace) {
                        // A block opening
                        if (args.size() == 0) throw ASTException("ghost braces");
                        if (args[0].type != Tok::Word) {
                            std::cerr << "At line: " << args[0].line + 1 << '\n';
                            throw ASTException("invalid block name syntax, only type 'word' is allowed");
                        }

                        // Check the token with the registry
                        if (!checkRegistry(currb.name, args[0].text)) {
                            std::cerr << "At line: " << args[0].line + 1 << " Token: " << args[0].text << '\n';
                            throw ASTException("invalid token defined");
                        }

                        struct Block blck(args[0].text);
                        blck.args = extract(args);
                        
                        walk(blck);

                        currb.children.push_back(blck);
                        args.clear();


                    } else if (t.type == Tok::Semi) {
                        
                        if (args.size() == 0) throw ASTException("ghost braces");
                        if (args[0].type != Tok::Word) {
                            std::cerr << "At line: " << args[0].line + 1 << '\n';
                            throw ASTException("invalid block name syntax, only type 'word' is allowed");
                        }

                        // Check the token with the registry
                        if (!checkRegistry(currb.name, args[0].text)) {
                            std::cerr << "At line: " << args[0].line + 1 << " Token: " << args[0].text << '\n';
                            throw ASTException("invalid token defined");
                        }

                        struct Directive dir(args[0].text, args[0].line);
                        dir.args = extract(args);
                        currb.directives.push_back(dir);

                        args.clear();

                    } else if (t.type == Tok::RBrace) {

                        if (currb.name == "root") { 
                            std::cerr << "At line: " << t.line + 1 << " Col: "  << t.col << '\n';
                            throw ASTException("dangling closing braces");
                        }
                        // end of this block's context
                        if (args.size() > 0) {
                            std::cerr << "At line: " << t.line + 1 << " Col: "  << t.col << '\n';
                            throw ASTException("non-terminated blocks or directives");
                        }
                        break;
                    } else if (t.type == Tok::End) {
                        // After consuming all the tokens the root will return to this branch when
                        // It sees the END token. So if before returning to the root block any block ending
                        // will throw this exception of unclosed context of blocks/directives 
                        if (currb.name != "root") throw ASTException("unclosed block context or directives in config");
                        else break;
                    }

                    if (t.type == Tok::Word || t.type == Tok::String) args.push_back(t);
                    t = lex.next();
                }

            };

            walk(root);
        }
};