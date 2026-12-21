#ifndef tools_task_parse_h
#define tools_task_parse_h

// The new task language's line parser - stage 1 of the language rewrite
// (2026-12-21). One line of a .task file goes in, a PARSED_LINE comes out.
// Nothing in olli calls this yet: the running script code still uses the
// [MARKER] commands in tools_task_script.cpp. Later stages hand each parsed
// line to the command_*() functions there.
//
// The language, in short:
//   * One statement per line. "//" starts a comment (outside quotes).
//   * Text is written in "quotes" (escapes: \n \t \" \\) and joined with +.
//   * Every variable is a string. Numbers only appear as literal arguments,
//     such as the 30 in ask_user("text", 30).
//   * x = to_ai("...")        a function call, its result kept in a variable
//     to_user("...")          a function call with no result kept
//     x = "a " + y            plain assignment
//     if (x is "a strong yes")     the model judges x against the description
//     if (x == "quit")             exact text match, no model call
//     true: / maybe: / false:      the branch lines under an if, each followed
//                                  by ONE statement
//     label name / goto name / sub name / end sub / call name / return
//
// This file only reads text. It never runs anything, never talks to the model
// and never knows what a function does - only its name, how many arguments it
// takes and whether its result may, must or can not be kept.

#include <map>
#include <string>
#include <vector>

// One piece of an expression.
struct TASK_TERM
{
    enum class KIND
    {
        TEXT,       // "quoted text" - value holds it with the escapes already turned into real characters
        NAME,       // a variable - value holds its name
        NUMBER      // a number as typed, such as 30 - value holds the digits
    };

    KIND kind = KIND::TEXT;
    std::string value;
};

// Terms joined with +, for example:  "Is '" + dog_name + "' a dog?"
struct TASK_EXPR
{
    std::vector<TASK_TERM> terms;
};

enum class LINE_KIND
{
    NONE,       // blank line, or only a comment
    ASSIGN,     // x = "text" + y                  uses: target, value
    CALL,       // to_ai("...") or x = ask_ai("...")   uses: function, args, target (empty if the result is not kept)
    IF,         // if (a is "b") or if (a == "b")      uses: left, op ("is" or "=="), right
    BRANCH,     // true: / maybe: / false: + one statement   uses: branch_word, branch_text
    LABEL,      // label name                      uses: name
    GOTO,       // goto name                       uses: name
    SUB,        // sub name                        uses: name
    END_SUB,    // end sub
    CALL_SUB,   // call name                       uses: name
    RETURN,     // return
    ERROR       // the line could not be understood - error says why
};

struct PARSED_LINE
{
    LINE_KIND kind = LINE_KIND::NONE;
    std::string error;

    std::string target;             // ASSIGN, CALL
    TASK_EXPR value;                // ASSIGN

    std::string function;           // CALL
    std::vector<TASK_EXPR> args;    // CALL

    TASK_EXPR left;                 // IF
    std::string op;                 // IF
    TASK_EXPR right;                // IF

    std::string name;               // LABEL, GOTO, SUB, CALL_SUB
    std::string branch_word;        // BRANCH: "true", "maybe" or "false"
    std::string branch_text;        // BRANCH: the statement after the colon, already checked to be a plain one
};

// Reads one line. A line that can't be understood comes back as
// LINE_KIND::ERROR with a plain-words message (the caller adds the line).
PARSED_LINE parse_task_line(const std::string& text);

// Turns an expression into its text, looking each variable up in 'variables'.
// Returns false and sets 'error' if a variable has not been set yet.
bool evaluate_expr(const TASK_EXPR& expr, const std::map<std::string, std::string>& variables, std::string& result, std::string& error);

#endif
