#pragma once

#include <cstdint>
#include <cstdio>
#include <ios>
#include <iostream>
#include <unordered_map>
#include <exception>
#include <fstream>
#include <string>

const std::unordered_map<char, bool> WHITEs = {
    {' ', true},
    {'\n', true},
    {'\t', true},
    {'\r', true}
};


class LexerException : public std::exception {
    public:
        /** Constructor (C strings).
        *  @param message C-style string error message.
        *                 The string contents are copied upon construction.
        *                 Hence, responsibility for deleting the char* lies
        *                 with the caller. 
        */
        explicit LexerException(const char* message)
            : msg_(message) {}

        /** Constructor (C++ STL strings).
        *  @param message The error message.
        */
        explicit LexerException(const std::string& message)
            : msg_(message) {}

        /** Destructor.
        * Virtual to allow for subclassing.
        */
        virtual ~LexerException() noexcept {}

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

// The types of tokens possible in the configuration file 
enum class Tok { Word, String, LBrace, RBrace, Semi, End };

// Token struct : Type, text, and Pos
struct Token { 
    Tok type; 
    std::string text; 
    uint64_t line, col; 
};

class Lexer {
    private:
        // The filestream of the input configuration;
        std::ifstream fs;
        // The current cursor of the character being read
        // The Line Begin (lbegin) cursor for each line
        // cursor - lbegin = col of interest, lbegin - begin = rows
        size_t line = 0, curr = 0, lbegin = 0;

        bool get(char& ch) {
            if (!fs.get(ch)) return false;
            curr++;
            if (ch == '\n') {
                line++;
                lbegin = curr;
            }
            return true;
        }

    public:
        explicit Lexer(const std::string& fPath) {
            fs.open(fPath);
            if (!fs.is_open()) {
                throw LexerException("config path cannot be opened");
            }
        }

        ~Lexer() {}
        
        // skips whitespace and '#' comments; handles "quoted strings"
        Token next() {
            Token tok {};
            char c;

            while (get(c)) {
                // Skip the whitespace characters
                if (WHITEs.find(c) != WHITEs.end()) {
                    continue;
                }
                
                // Comments handling
                if (c == '#') {
                    // Search till '\n' character and skip everything till then
                    while (get(c)) {
                        if (c == '\n') break;
                    }
                    continue;
                }

                tok.line = line;
                tok.col = static_cast<uint64_t>(curr - 1 - lbegin);
                tok.text.push_back(c);

                if (c == '{') tok.type = Tok::LBrace;
                else if (c == '}') tok.type = Tok::RBrace;
                else if (c == ';') tok.type = Tok::Semi;
                else if (c == '"' || c == '\'') {
                    bool dquote = c == '"';
                    bool open = true;

                    tok.text.pop_back();    // remove the quote pushed into token text
                    
                    while(fs.peek() != std::char_traits<char>::eof()) {
                        const char next = static_cast<char>(fs.peek());
                        if (dquote && next == '"') {open = false; break;}
                        if (!dquote && next == '\'') {open = false; break;}

                        get(c);
                        tok.text.push_back(c);
                    }
                    if (open) {
                        throw LexerException("unclosed quotes in config");
                    }
                    // consume the next quotation character so that the next read skips that
                    get(c);
                    tok.type = Tok::String;

                }
                else {
                    while (fs.peek() != std::char_traits<char>::eof()) {
                        const char next = static_cast<char>(fs.peek());
                        if (WHITEs.find(next) != WHITEs.end() ||
                            next == '#' || next == '{' || next == '}' || next == ';') {
                            break;
                        }
                        get(c);
                        tok.text.push_back(c);
                    }
                    tok.type = Tok::Word;
                }
                return tok;

            }

            tok.type = Tok::End;
            tok.line = line;
            fs.close();

            return tok;
        }   
};