// The new task language's line parser. See tools_task_parse.h for the language
// and for what this file does and does not do.

#include "tools_task_parse.h"

// ---- the functions the language has ----
//
// Only what the parser needs to check a line: the name, how many arguments it
// takes, and what the result may do. What each one DOES is for the later
// stages (tools_task_script.cpp).

enum class RESULT_RULE
{
    NONE,       // gives nothing back - "x = to_user(...)" is an error
    OPTIONAL,   // the result may be kept in a variable or left alone
    REQUIRED    // only worth calling for its result - "ask_ai(...)" alone is an error
};

struct FUNCTION_INFO
{
    const char* name;
    size_t min_args;
    size_t max_args;
    RESULT_RULE result;
};

static const FUNCTION_INFO FUNCTIONS[] =
{
    { "to_user",         1, 1, RESULT_RULE::NONE     },
    { "to_history",      1, 1, RESULT_RULE::NONE     },
    { "to_ai",           1, 1, RESULT_RULE::OPTIONAL },
    { "ask_user",        1, 2, RESULT_RULE::OPTIONAL },
    { "ask_ai",          1, 1, RESULT_RULE::REQUIRED },
    { "pause",           0, 0, RESULT_RULE::NONE     },
    { "wait_for_result", 0, 0, RESULT_RULE::NONE     },
    { "stop",            0, 0, RESULT_RULE::NONE     },
    { "run",             1, 1, RESULT_RULE::NONE     },
    { "file_in",         1, 1, RESULT_RULE::REQUIRED },
    { "file_append",     2, 2, RESULT_RULE::NONE     },
    { "keyboard_input",  1, 1, RESULT_RULE::NONE     },
    { "tts_output",      1, 1, RESULT_RULE::NONE     },
    { "echo_input",      1, 1, RESULT_RULE::NONE     }
};

static const FUNCTION_INFO* find_function(const std::string& name)
{
    for (const FUNCTION_INFO& info : FUNCTIONS)
    {
        if (name == info.name)
        {
            return &info;
        }
    }
    return nullptr;
}

// Words that can't be used as a variable, label or sub name.
static bool is_reserved(const std::string& word)
{
    static const char* WORDS[] = { "if", "is", "true", "maybe", "false", "label", "goto", "sub", "end", "call", "return" };

    for (const char* reserved : WORDS)
    {
        if (word == reserved)
        {
            return true;
        }
    }
    return find_function(word) != nullptr;
}

// ---- cutting a line into tokens ----

enum class TOKEN_KIND
{
    NAME, TEXT, NUMBER, PLUS, EQUALS, EQUALS_EQUALS, OPEN, CLOSE, COMMA, COLON,
    END     // always the last token
};

struct TOKEN
{
    TOKEN_KIND kind;
    std::string value;
    size_t position;    // where in the line it started
};

static bool is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static bool is_name_start(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool tokenize(const std::string& text, std::vector<TOKEN>& tokens, std::string& error)
{
    size_t i = 0;

    while (i < text.size())
    {
        char c = text[i];

        if (c == ' ' || c == '\t' || c == '\r')
        {
            ++i;
        }
        else if (c == '/' && i + 1 < text.size() && text[i + 1] == '/')
        {
            break;      // a comment: the rest of the line is ignored
        }
        else if (c == '"')
        {
            size_t start = i;
            std::string value;
            bool closed = false;
            ++i;

            while (i < text.size() && !closed)
            {
                char d = text[i];

                if (d == '"')
                {
                    closed = true;
                    ++i;
                }
                else if (d == '\\')
                {
                    if (i + 1 >= text.size())
                    {
                        error = "missing closing quote";
                        return false;
                    }

                    char e = text[i + 1];
                    if (e == 'n')       value += '\n';
                    else if (e == 't')  value += '\t';
                    else if (e == '"')  value += '"';
                    else if (e == '\\') value += '\\';
                    else
                    {
                        error = std::string("unknown escape \\") + e + " (the ones that exist: \\n \\t \\\" \\\\)";
                        return false;
                    }
                    i += 2;
                }
                else
                {
                    value += d;
                    ++i;
                }
            }

            if (!closed)
            {
                error = "missing closing quote";
                return false;
            }
            tokens.push_back({ TOKEN_KIND::TEXT, value, start });
        }
        else if (is_digit(c))
        {
            size_t start = i;
            while (i < text.size() && (is_digit(text[i]) || text[i] == '.'))
            {
                ++i;
            }
            tokens.push_back({ TOKEN_KIND::NUMBER, text.substr(start, i - start), start });
        }
        else if (is_name_start(c))
        {
            size_t start = i;
            while (i < text.size() && (is_name_start(text[i]) || is_digit(text[i])))
            {
                ++i;
            }
            tokens.push_back({ TOKEN_KIND::NAME, text.substr(start, i - start), start });
        }
        else if (c == '=')
        {
            if (i + 1 < text.size() && text[i + 1] == '=')
            {
                tokens.push_back({ TOKEN_KIND::EQUALS_EQUALS, "==", i });
                i += 2;
            }
            else
            {
                tokens.push_back({ TOKEN_KIND::EQUALS, "=", i });
                ++i;
            }
        }
        else if (c == '+') { tokens.push_back({ TOKEN_KIND::PLUS,  "+", i }); ++i; }
        else if (c == '(') { tokens.push_back({ TOKEN_KIND::OPEN,  "(", i }); ++i; }
        else if (c == ')') { tokens.push_back({ TOKEN_KIND::CLOSE, ")", i }); ++i; }
        else if (c == ',') { tokens.push_back({ TOKEN_KIND::COMMA, ",", i }); ++i; }
        else if (c == ':') { tokens.push_back({ TOKEN_KIND::COLON, ":", i }); ++i; }
        else
        {
            error = std::string("unexpected character '") + c + "'";
            return false;
        }
    }

    tokens.push_back({ TOKEN_KIND::END, "", text.size() });
    return true;
}

// The token at index k, or the END token if the line is shorter than that.
static const TOKEN& at(const std::vector<TOKEN>& tokens, size_t k)
{
    return k < tokens.size() ? tokens[k] : tokens.back();
}

// ---- reading expressions and calls ----

// text, number or variable, joined by +. Stops at the first token that is not
// a +, leaving pos on it.
static bool parse_expr(const std::vector<TOKEN>& tokens, size_t& pos, TASK_EXPR& expr, std::string& error)
{
    while (true)
    {
        const TOKEN& token = at(tokens, pos);
        TASK_TERM term;
        term.value = token.value;

        if (token.kind == TOKEN_KIND::TEXT)
        {
            term.kind = TASK_TERM::KIND::TEXT;
        }
        else if (token.kind == TOKEN_KIND::NUMBER)
        {
            term.kind = TASK_TERM::KIND::NUMBER;
        }
        else if (token.kind == TOKEN_KIND::NAME)
        {
            if (is_reserved(token.value))
            {
                error = "'" + token.value + "' is a word of the language, not a variable";
                return false;
            }
            term.kind = TASK_TERM::KIND::NAME;
        }
        else
        {
            error = "expected a quoted text, a number or a variable";
            return false;
        }

        expr.terms.push_back(term);
        ++pos;

        if (at(tokens, pos).kind != TOKEN_KIND::PLUS)
        {
            return true;
        }
        ++pos;
    }
}

// name ( argument, argument ) - pos must be on the name. Leaves pos after the ")".
static bool parse_call(const std::vector<TOKEN>& tokens, size_t& pos, PARSED_LINE& line, std::string& error)
{
    const std::string name = at(tokens, pos).value;
    const FUNCTION_INFO* info = find_function(name);

    if (info == nullptr)
    {
        error = "there is no function called '" + name + "'";
        return false;
    }

    line.function = name;
    pos += 2;       // the name and the "("

    if (at(tokens, pos).kind != TOKEN_KIND::CLOSE)
    {
        while (true)
        {
            TASK_EXPR arg;
            if (!parse_expr(tokens, pos, arg, error))
            {
                return false;
            }
            line.args.push_back(arg);

            if (at(tokens, pos).kind != TOKEN_KIND::COMMA)
            {
                break;
            }
            ++pos;
        }
    }

    if (at(tokens, pos).kind != TOKEN_KIND::CLOSE)
    {
        error = "expected ')' to close " + name + "(";
        return false;
    }
    ++pos;

    if (line.args.size() < info->min_args || line.args.size() > info->max_args)
    {
        std::string wanted = std::to_string(info->min_args);
        if (info->max_args != info->min_args)
        {
            wanted += " to " + std::to_string(info->max_args);
        }
        error = name + "() takes " + wanted + " argument(s), but this has " + std::to_string(line.args.size());
        return false;
    }

    return true;
}

static PARSED_LINE make_error(const std::string& message)
{
    PARSED_LINE line;
    line.kind = LINE_KIND::ERROR;
    line.error = message;
    return line;
}

// Nothing may follow a finished statement.
static bool expect_end(const std::vector<TOKEN>& tokens, size_t pos, std::string& error)
{
    const TOKEN& token = at(tokens, pos);

    if (token.kind != TOKEN_KIND::END)
    {
        error = "did not expect '" + token.value + "' here - a statement ends at the end of the line";
        return false;
    }
    return true;
}

static std::string trimmed(const std::string& text)
{
    size_t first = text.find_first_not_of(" \t\r");
    if (first == std::string::npos)
    {
        return "";
    }
    size_t last = text.find_last_not_of(" \t\r");
    return text.substr(first, last - first + 1);
}

// ---- one line ----

PARSED_LINE parse_task_line(const std::string& text)
{
    std::vector<TOKEN> tokens;
    std::string error;

    if (!tokenize(text, tokens, error))
    {
        return make_error(error);
    }

    PARSED_LINE line;

    if (at(tokens, 0).kind == TOKEN_KIND::END)
    {
        return line;    // kind NONE
    }

    if (at(tokens, 0).kind != TOKEN_KIND::NAME)
    {
        return make_error("a line has to start with a word, such as a variable or a function name");
    }

    const std::string word = at(tokens, 0).value;

    // label x / goto x / sub x / call x
    if (word == "label" || word == "goto" || word == "sub" || word == "call")
    {
        const TOKEN& name = at(tokens, 1);

        if (name.kind != TOKEN_KIND::NAME || is_reserved(name.value))
        {
            return make_error("'" + word + "' has to be followed by a name of your own");
        }
        if (!expect_end(tokens, 2, error))
        {
            return make_error(error);
        }

        line.name = name.value;
        if (word == "label")     line.kind = LINE_KIND::LABEL;
        else if (word == "goto") line.kind = LINE_KIND::GOTO;
        else if (word == "sub")  line.kind = LINE_KIND::SUB;
        else                     line.kind = LINE_KIND::CALL_SUB;
        return line;
    }

    // end sub
    if (word == "end")
    {
        if (at(tokens, 1).kind != TOKEN_KIND::NAME || at(tokens, 1).value != "sub" || !expect_end(tokens, 2, error))
        {
            return make_error("expected 'end sub'");
        }
        line.kind = LINE_KIND::END_SUB;
        return line;
    }

    // return
    if (word == "return")
    {
        if (!expect_end(tokens, 1, error))
        {
            return make_error(error);
        }
        line.kind = LINE_KIND::RETURN;
        return line;
    }

    // if (a is "b")   or   if (a == "b")
    if (word == "if")
    {
        if (at(tokens, 1).kind != TOKEN_KIND::OPEN)
        {
            return make_error("expected '(' after if");
        }

        size_t pos = 2;
        if (!parse_expr(tokens, pos, line.left, error))
        {
            return make_error(error);
        }

        const TOKEN& op = at(tokens, pos);
        if (op.kind == TOKEN_KIND::NAME && op.value == "is")
        {
            line.op = "is";
        }
        else if (op.kind == TOKEN_KIND::EQUALS_EQUALS)
        {
            line.op = "==";
        }
        else
        {
            return make_error("expected 'is' or '==' after the first part of the condition");
        }
        ++pos;

        if (!parse_expr(tokens, pos, line.right, error))
        {
            return make_error(error);
        }
        if (at(tokens, pos).kind != TOKEN_KIND::CLOSE)
        {
            return make_error("expected ')' at the end of the condition");
        }
        ++pos;
        if (!expect_end(tokens, pos, error))
        {
            return make_error(error);
        }

        line.kind = LINE_KIND::IF;
        return line;
    }

    // true: statement / maybe: statement / false: statement
    if ((word == "true" || word == "maybe" || word == "false") && at(tokens, 1).kind == TOKEN_KIND::COLON)
    {
        std::string rest = trimmed(text.substr(at(tokens, 1).position + 1));
        PARSED_LINE inner = parse_task_line(rest);

        if (inner.kind == LINE_KIND::ERROR)
        {
            return make_error("in the " + word + ": branch - " + inner.error);
        }
        if (inner.kind == LINE_KIND::NONE)
        {
            return make_error("the " + word + ": branch has no statement after the colon");
        }
        if (inner.kind != LINE_KIND::ASSIGN && inner.kind != LINE_KIND::CALL && inner.kind != LINE_KIND::GOTO &&
            inner.kind != LINE_KIND::CALL_SUB && inner.kind != LINE_KIND::RETURN)
        {
            return make_error("a branch holds one plain statement (a call, an assignment, goto, call or return) - use 'call' for anything bigger");
        }

        line.kind = LINE_KIND::BRANCH;
        line.branch_word = word;
        line.branch_text = rest;
        return line;
    }

    // x = a function call, or x = "text" + y
    if (at(tokens, 1).kind == TOKEN_KIND::EQUALS)
    {
        if (is_reserved(word))
        {
            return make_error("'" + word + "' is a word of the language, not a variable");
        }

        line.target = word;
        size_t pos = 2;

        if (at(tokens, 2).kind == TOKEN_KIND::NAME && at(tokens, 3).kind == TOKEN_KIND::OPEN)
        {
            const FUNCTION_INFO* info = find_function(at(tokens, 2).value);

            if (!parse_call(tokens, pos, line, error))
            {
                return make_error(error);
            }
            if (info != nullptr && info->result == RESULT_RULE::NONE)
            {
                return make_error(line.function + "() gives nothing back, so there is nothing to put in '" + word + "'");
            }
            line.kind = LINE_KIND::CALL;
        }
        else
        {
            if (!parse_expr(tokens, pos, line.value, error))
            {
                return make_error(error);
            }
            line.kind = LINE_KIND::ASSIGN;
        }

        if (!expect_end(tokens, pos, error))
        {
            return make_error(error);
        }
        return line;
    }

    // a function call whose result is not kept
    if (at(tokens, 1).kind == TOKEN_KIND::OPEN)
    {
        size_t pos = 0;
        const FUNCTION_INFO* info = find_function(word);

        if (!parse_call(tokens, pos, line, error))
        {
            return make_error(error);
        }
        if (info != nullptr && info->result == RESULT_RULE::REQUIRED)
        {
            return make_error(word + "() gives an answer back, so it has to be kept: x = " + word + "(...)");
        }
        if (!expect_end(tokens, pos, error))
        {
            return make_error(error);
        }
        line.kind = LINE_KIND::CALL;
        return line;
    }

    return make_error("could not understand this line");
}

// ---- values ----

bool evaluate_expr(const TASK_EXPR& expr, const std::map<std::string, std::string>& variables, std::string& result, std::string& error)
{
    result.clear();

    for (const TASK_TERM& term : expr.terms)
    {
        if (term.kind == TASK_TERM::KIND::NAME)
        {
            auto found = variables.find(term.value);

            if (found == variables.end())
            {
                error = "the variable '" + term.value + "' has not been set";
                return false;
            }
            result += found->second;
        }
        else
        {
            result += term.value;
        }
    }
    return true;
}
