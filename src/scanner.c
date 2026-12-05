#include "tree_sitter/array.h"
#include "tree_sitter/parser.h"

#include <assert.h>
#include <ctype.h>
#include <string.h>
#include <wctype.h>

enum TokenType {
    HEREDOC_START,
    SIMPLE_HEREDOC_BODY,
    HEREDOC_BODY_BEGINNING,
    HEREDOC_CONTENT,
    HEREDOC_END,
    FILE_DESCRIPTOR,
    EMPTY_VALUE,
    CONCAT,
    VARIABLE_NAME,
    TEST_OPERATOR,
    REGEX,
    REGEX_NO_SLASH,
    REGEX_NO_SPACE,
    EXPANSION_WORD,
    EXTGLOB_PATTERN,
    BARE_DOLLAR,
    BRACE_START,
    IMMEDIATE_DOUBLE_HASH,
    EXTERNAL_EXPANSION_SYM_HASH,
    EXTERNAL_EXPANSION_SYM_BANG,
    EXTERNAL_EXPANSION_SYM_EQUAL,
    CLOSING_BRACE,
    CLOSING_BRACKET,
    HEREDOC_ARROW,
    HEREDOC_ARROW_DASH,
    NEWLINE,
    OPENING_PAREN,
    ESAC,
    EXPANSION_CONCAT,
    BACKTICK_ENTER,
    BACKTICK_CLOSE,
    BACKTICK_COMMENT,
    SUBSCRIPT_NAME,
    TEST_CLOSE_MARKER,
    DOLLAR_PAREN_SUBSHELL,
    LONE_OPERATOR,
    TIME_OPTION,
    TIME_END_OPTIONS,
    LONE_BACKSLASH,
    EOF_CONTINUATION,
    ERROR_RECOVERY,
};

typedef Array(char) String;

typedef struct {
    bool is_raw;
    bool started;
    bool allows_indent;
    String delimiter;
    String current_leading_word;
} Heredoc;

#define heredoc_new()                                                                                                  \
    {                                                                                                                  \
        .is_raw = false,                                                                                               \
        .started = false,                                                                                              \
        .allows_indent = false,                                                                                        \
        .delimiter = array_new(),                                                                                      \
        .current_leading_word = array_new(),                                                                           \
    };

typedef struct {
    uint8_t last_glob_paren_depth;
    bool ext_was_in_double_quote;
    bool ext_saw_outside_quote;
    Array(Heredoc) heredocs;
} Scanner;

/* Writes code point `c` as UTF-8 into `out` (at most 4 bytes) and returns the byte count. */
static inline uint32_t encode_utf8(int32_t c, char *out) {
    if (c < 0x80) {
        out[0] = (char)c;
        return 1;
    }
    if (c < 0x800) {
        out[0] = (char)(0xC0 | (c >> 6));
        out[1] = (char)(0x80 | (c & 0x3F));
        return 2;
    }
    if (c < 0x10000) {
        out[0] = (char)(0xE0 | (c >> 12));
        out[1] = (char)(0x80 | ((c >> 6) & 0x3F));
        out[2] = (char)(0x80 | (c & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (c >> 18));
    out[1] = (char)(0x80 | ((c >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((c >> 6) & 0x3F));
    out[3] = (char)(0x80 | (c & 0x3F));
    return 4;
}

static inline void push_code_point(String *string, int32_t c) {
    char bytes[4];
    uint32_t n = encode_utf8(c, bytes);
    for (uint32_t i = 0; i < n; i++) {
        array_push(string, bytes[i]);
    }
}

static inline void advance(TSLexer *lexer) { lexer->advance(lexer, false); }

static inline void skip(TSLexer *lexer) { lexer->advance(lexer, true); }

static inline bool in_error_recovery(const bool *valid_symbols) { return valid_symbols[ERROR_RECOVERY]; }

static inline void reset_string(String *string) {
    if (string->size > 0) {
        memset(string->contents, 0, string->size);
        array_clear(string);
    }
}

static inline void reset_heredoc(Heredoc *heredoc) {
    heredoc->is_raw = false;
    heredoc->started = false;
    heredoc->allows_indent = false;
    reset_string(&heredoc->delimiter);
}

static inline void reset(Scanner *scanner) {
    for (uint32_t i = 0; i < scanner->heredocs.size; i++) {
        reset_heredoc(array_get(&scanner->heredocs, i));
    }
}

static unsigned serialize(Scanner *scanner, char *buffer) {
    uint32_t size = 0;

    buffer[size++] = (char)scanner->last_glob_paren_depth;
    buffer[size++] = (char)scanner->ext_was_in_double_quote;
    buffer[size++] = (char)scanner->ext_saw_outside_quote;
    buffer[size++] = (char)scanner->heredocs.size;

    for (uint32_t i = 0; i < scanner->heredocs.size; i++) {
        Heredoc *heredoc = array_get(&scanner->heredocs, i);
        if (size + 3 + sizeof(uint32_t) + heredoc->delimiter.size >= TREE_SITTER_SERIALIZATION_BUFFER_SIZE) {
            return 0;
        }

        buffer[size++] = (char)heredoc->is_raw;
        buffer[size++] = (char)heredoc->started;
        buffer[size++] = (char)heredoc->allows_indent;

        memcpy(&buffer[size], &heredoc->delimiter.size, sizeof(uint32_t));
        size += sizeof(uint32_t);
        if (heredoc->delimiter.size > 0) {
            memcpy(&buffer[size], heredoc->delimiter.contents, heredoc->delimiter.size);
            size += heredoc->delimiter.size;
        }
    }
    return size;
}

static void deserialize(Scanner *scanner, const char *buffer, unsigned length) {
    if (length == 0) {
        reset(scanner);
    } else {
        uint32_t size = 0;
        scanner->last_glob_paren_depth = buffer[size++];
        scanner->ext_was_in_double_quote = buffer[size++];
        scanner->ext_saw_outside_quote = buffer[size++];
        uint32_t heredoc_count = (unsigned char)buffer[size++];
        for (uint32_t i = 0; i < heredoc_count; i++) {
            Heredoc *heredoc = NULL;
            if (i < scanner->heredocs.size) {
                heredoc = array_get(&scanner->heredocs, i);
            } else {
                Heredoc new_heredoc = heredoc_new();
                array_push(&scanner->heredocs, new_heredoc);
                heredoc = array_back(&scanner->heredocs);
            }

            heredoc->is_raw = buffer[size++];
            heredoc->started = buffer[size++];
            heredoc->allows_indent = buffer[size++];

            memcpy(&heredoc->delimiter.size, &buffer[size], sizeof(uint32_t));
            size += sizeof(uint32_t);
            array_reserve(&heredoc->delimiter, heredoc->delimiter.size);

            if (heredoc->delimiter.size > 0) {
                memcpy(heredoc->delimiter.contents, &buffer[size], heredoc->delimiter.size);
                size += heredoc->delimiter.size;
            }
        }
        assert(size == length);
    }
}

// bash's word breaks, exactly: shell_break_chars "()<>;&| \t\n" (bash 5.3 syntax.h:30, used
// by the tokenizer at parse.y:5688). A carriage return, vertical tab or form feed is a word
// character, so `<<EOF` + CR + `X` has the delimiter `EOF` + CR + `X` (compix patch; iswspace
// ended the word at a CR, and the rest of bash's delimiter was lost, which hid the commands
// after bash's end line).
static inline bool is_word_metachar(int32_t c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '|' || c == '&' || c == ';' || c == '(' || c == ')' ||
           c == '<' || c == '>';
}

// The characters a backslash quotes inside double quotes (bash's slashify_in_quotes, without
// the newline, which the caller handles as a line continuation).
static inline bool is_dquote_escapable(int32_t c) {
    return c == '\\' || c == '`' || c == '$' || c == '"';
}

/**
 * Consume a "word" in POSIX parlance, and returns it unquoted.
 *
 * This is an approximate implementation that doesn't deal with any
 * POSIX-mandated substitution, and assumes the default value for
 * IFS.
 */
static bool advance_word(TSLexer *lexer, String *unquoted_word, bool *quoted) {
    bool empty = true;
    bool closed = false;
    *quoted = false;

    // An unquoted part ends at a shell metacharacter, so `<<E;` has the delimiter `E`; a quoted part
    // or an escaped character keeps them (`<<'E;'`, `<<E\;`), and a quote may start in the middle
    // of the word (`<<E'x'`). `*quoted` tells whether any part was quoted (compix patch; upstream
    // ended an unquoted word only at white space and read a quote only at its start).
    while (lexer->lookahead && !is_word_metachar(lexer->lookahead)) {
        if (lexer->lookahead == '\'' || lexer->lookahead == '"') {
            int32_t quote = lexer->lookahead;
            *quoted = true;
            advance(lexer);
            while (lexer->lookahead && lexer->lookahead != quote && lexer->lookahead != '\n') {
                // Quote removal (bash 5.3 subst.c string_quote_removal): a single-quoted part is
                // kept as it is, backslash included; in a double-quoted part a backslash is
                // dropped only before $ ` " \ or a newline (slashify_in_quotes in syntax.h) and
                // stays before anything else (compix patch; upstream dropped every backslash, so
                // <<'E\F' ended at EF and hid the commands after it).
                if (quote == '"' && lexer->lookahead == '\\') {
                    advance(lexer);
                    if (!lexer->lookahead) {
                        return false;
                    }
                    if (lexer->lookahead == '\n') {
                        advance(lexer);
                        continue;
                    }
                    if (!is_dquote_escapable(lexer->lookahead)) {
                        empty = false;
                        push_code_point(unquoted_word, '\\');
                    }
                }
                empty = false;
                push_code_point(unquoted_word, lexer->lookahead);
                advance(lexer);
            }
            closed = lexer->lookahead == quote;
            if (!closed) {
                break;
            }
            advance(lexer);
            continue;
        }
        if (lexer->lookahead == '\\') {
            advance(lexer);
            if (!lexer->lookahead) {
                return false;
            }
            // a backslash and a newline are a line continuation: bash removes them from the word
            if (lexer->lookahead == '\n') {
                advance(lexer);
                continue;
            }
            *quoted = true;
        }
        empty = false;
        // a delimiter like é is kept as UTF-8 bytes, not cut to one byte (compix patch)
        push_code_point(unquoted_word, lexer->lookahead);
        advance(lexer);
    }
    array_push(unquoted_word, '\0');

    // cat <<'': a quoted delimiter may be empty, and the heredoc then ends at the first empty line
    // (compix patch)
    return !empty || closed;
}

// The lexer is past a `$`: it is a bare `$` unless what follows can start an expansion.
static inline bool finish_bare_dollar(TSLexer *lexer) {
    lexer->result_symbol = BARE_DOLLAR;
    lexer->mark_end(lexer);
    // grep -q 404$, sed s/x$/y/: a `$` that cannot start an expansion is a literal (compix patch;
    // upstream took it only before a blank or a quote).
    int32_t c = lexer->lookahead;
    if (lexer->eof(lexer) || c == '\"') {
        return true;
    }
    return !(iswalnum(c) || c == '_' || c == '{' || c == '(' || c == '[' || c == '\'' || c == '@' ||
             c == '*' || c == '#' || c == '?' || c == '-' || c == '$' || c == '!' || c == '`');
}

static inline bool scan_bare_dollar(TSLexer *lexer) {
    while (iswspace(lexer->lookahead) && lexer->lookahead != '\n' && !lexer->eof(lexer)) {
        skip(lexer);
    }

    if (lexer->lookahead == '$') {
        advance(lexer);
        return finish_bare_dollar(lexer);
    }

    return false;
}

static bool scan_heredoc_start(Heredoc *heredoc, TSLexer *lexer) {
    while (iswspace(lexer->lookahead)) {
        skip(lexer);
    }

    lexer->result_symbol = HEREDOC_START;
    bool quoted = false;
    bool found_delimiter = advance_word(lexer, &heredoc->delimiter, &quoted);
    heredoc->is_raw = quoted;
    if (!found_delimiter) {
        reset_string(&heredoc->delimiter);
        return false;
    }
    // A carriage return is not a blank to bash, so `<<EOF` + CR LF has the delimiter `EOF` + CR and
    // only a line `EOF` + CR ends it; advance_word keeps the CR, and whatever follows it up to a
    // word break, in the delimiter (compix patch; upstream ended the heredoc at `EOF` + CR whatever
    // the delimiter was).
    return found_delimiter;
}

static bool scan_heredoc_end_identifier(Heredoc *heredoc, TSLexer *lexer) {
    reset_string(&heredoc->current_leading_word);
    // Scan the first 'n' characters on this line, to see if they match the
    // heredoc delimiter
    int32_t size = 0;
    if (heredoc->delimiter.size > 0) {
        // Compared code point by code point against the UTF-8 bytes of the delimiter (compix patch;
        // upstream compared a code point with one byte, so <<é never ended).
        for (;;) {
            char bytes[4];
            if (lexer->lookahead == '\0' || lexer->lookahead == '\n') {
                break;
            }
            uint32_t n = encode_utf8(lexer->lookahead, bytes);
            if ((uint32_t)size + n > heredoc->delimiter.size ||
                memcmp(&heredoc->delimiter.contents[size], bytes, n) != 0 ||
                heredoc->current_leading_word.size >= heredoc->delimiter.size) {
                break;
            }
            for (uint32_t i = 0; i < n; i++) {
                array_push(&heredoc->current_leading_word, bytes[i]);
            }
            advance(lexer);
            size += (int32_t)n;
        }
    }
    array_push(&heredoc->current_leading_word, '\0');
    // The delimiter must be the whole line: `MODE=safe` does not end a <<MODE heredoc, nor does
    // `EOFX` end <<EOF (compix patch; upstream matched a prefix). A `)` may follow it: bash ends a
    // heredoc inside $( ) or <( ) at `EOF)`, with a warning. Outside them it does not, and the
    // parser still ends the heredoc there, which leaves an ERROR (it cannot tell the two apart
    // without grammar state). A CR is part of the delimiter, see scan_heredoc_start.
    if (!lexer->eof(lexer) && lexer->lookahead != '\n' && lexer->lookahead != ')') {
        return false;
    }
    return heredoc->delimiter.size == 0
               ? false
               : strcmp(heredoc->current_leading_word.contents, heredoc->delimiter.contents) == 0;
}

static bool scan_heredoc_content(Scanner *scanner, TSLexer *lexer, enum TokenType middle_type,
                                 enum TokenType end_type) {
    bool did_advance = false;
    Heredoc *heredoc = array_back(&scanner->heredocs);

    for (;;) {
        switch (lexer->lookahead) {
            case '\0': {
                if (lexer->eof(lexer) && did_advance) {
                    reset_heredoc(heredoc);
                    lexer->result_symbol = end_type;
                    return true;
                }
                return false;
            }

            case '\\': {
                did_advance = true;
                advance(lexer);
                advance(lexer);
                break;
            }

            case '$': {
                if (heredoc->is_raw) {
                    did_advance = true;
                    advance(lexer);
                    break;
                }
                if (did_advance) {
                    lexer->mark_end(lexer);
                    lexer->result_symbol = middle_type;
                    heredoc->started = true;
                    advance(lexer);
                    if (iswalpha(lexer->lookahead) || lexer->lookahead == '{' || lexer->lookahead == '(') {
                        return true;
                    }
                    break;
                }
                if (middle_type == HEREDOC_BODY_BEGINNING && lexer->get_column(lexer) == 0) {
                    lexer->result_symbol = middle_type;
                    heredoc->started = true;
                    return true;
                }
                return false;
            }

            case '\n': {
                if (!did_advance) {
                    skip(lexer);
                } else {
                    advance(lexer);
                }
                did_advance = true;
                if (heredoc->allows_indent) {
                    while (iswspace(lexer->lookahead)) {
                        advance(lexer);
                    }
                }
                lexer->result_symbol = heredoc->started ? middle_type : end_type;
                lexer->mark_end(lexer);
                if (scan_heredoc_end_identifier(heredoc, lexer)) {
                    if (lexer->result_symbol == HEREDOC_END) {
                        array_pop(&scanner->heredocs);
                    }
                    return true;
                }
                break;
            }

            default: {
                if (lexer->get_column(lexer) == 0) {
                    // an alternative is to check the starting column of the
                    // heredoc body and track that statefully
                    while (iswspace(lexer->lookahead)) {
                        if (did_advance) {
                            advance(lexer);
                        } else {
                            skip(lexer);
                        }
                    }
                    if (end_type != SIMPLE_HEREDOC_BODY) {
                        lexer->result_symbol = middle_type;
                        if (scan_heredoc_end_identifier(heredoc, lexer)) {
                            return true;
                        }
                    }
                    if (end_type == SIMPLE_HEREDOC_BODY) {
                        lexer->result_symbol = end_type;
                        lexer->mark_end(lexer);
                        if (scan_heredoc_end_identifier(heredoc, lexer)) {
                            return true;
                        }
                    }
                }
                did_advance = true;
                advance(lexer);
                break;
            }
        }
    }
}

// $((echo a || echo b) && echo ttf): bash 5.3 reads $(( ... )) as a balanced string and decides at
// expansion time (subst.c, param_expand): the text inside $( ) is arithmetic only when it starts with
// ( and its first group closes right before the final ), otherwise it is a command substitution whose
// body starts with a subshell ($((1) + (2)) is one too). Scan ahead to the end of the first group and
// return just `$(` in the second case; in the first the internal lexer reads $(( (compix patch).
enum DollarParenScan { DOLLAR_PAREN_NONE, DOLLAR_PAREN_NONE_AFTER_BLANK, DOLLAR_PAREN_TRUE, DOLLAR_PAREN_FALSE };

// Blanks are skipped only where no token that looks at a leading blank is valid; after a skipped blank
// the caller goes on without the concat tokens, which a blank rules out. Once the `$` is consumed the
// answer is final: a bare `$` is finished here, and `$(` or `$((` is left to the internal lexer.
static enum DollarParenScan scan_dollar_paren_subshell(TSLexer *lexer, const bool *valid_symbols) {
    // where a token that reads a `$` itself is valid, leave it alone
    if (valid_symbols[HEREDOC_BODY_BEGINNING] || valid_symbols[SIMPLE_HEREDOC_BODY] || valid_symbols[HEREDOC_CONTENT] ||
        valid_symbols[HEREDOC_END] || valid_symbols[REGEX] || valid_symbols[REGEX_NO_SLASH] ||
        valid_symbols[REGEX_NO_SPACE] || valid_symbols[EXPANSION_WORD]) {
        return DOLLAR_PAREN_NONE;
    }
    bool skipped = false;
    // x= y: the empty value looks at the blank after the `=`
    while (!valid_symbols[EMPTY_VALUE] && (lexer->lookahead == ' ' || lexer->lookahead == '\t')) {
        skip(lexer);
        skipped = true;
    }
    // with no blank before it, a $ may continue the previous word: the concat token comes first
    if (lexer->lookahead != '$' ||
        (!skipped && (valid_symbols[CONCAT] || valid_symbols[EXPANSION_CONCAT]))) {
        return skipped ? DOLLAR_PAREN_NONE_AFTER_BLANK : DOLLAR_PAREN_NONE;
    }
    advance(lexer);
    if (lexer->lookahead != '(') {
        return valid_symbols[BARE_DOLLAR] && finish_bare_dollar(lexer) ? DOLLAR_PAREN_TRUE : DOLLAR_PAREN_FALSE;
    }
    advance(lexer);
    lexer->mark_end(lexer);
    if (lexer->lookahead != '(') {
        return DOLLAR_PAREN_FALSE;
    }
    uint32_t depth = 0;
    while (!lexer->eof(lexer)) {
        switch (lexer->lookahead) {
            case '\\':
                advance(lexer);
                if (!lexer->eof(lexer)) {
                    advance(lexer);
                }
                break;
            case '\'':
                advance(lexer);
                while (lexer->lookahead != '\'' && !lexer->eof(lexer)) {
                    advance(lexer);
                }
                if (lexer->eof(lexer)) {
                    return DOLLAR_PAREN_FALSE;
                }
                advance(lexer);
                break;
            case '"':
                advance(lexer);
                while (lexer->lookahead != '"' && !lexer->eof(lexer)) {
                    if (lexer->lookahead == '\\') {
                        advance(lexer);
                        if (lexer->eof(lexer)) {
                            return DOLLAR_PAREN_FALSE;
                        }
                    }
                    advance(lexer);
                }
                if (lexer->eof(lexer)) {
                    return DOLLAR_PAREN_FALSE;
                }
                advance(lexer);
                break;
            case '(':
                depth++;
                advance(lexer);
                break;
            case ')':
                advance(lexer);
                if (--depth == 0) {
                    if (lexer->lookahead == ')') {
                        return DOLLAR_PAREN_FALSE;
                    }
                    lexer->result_symbol = DOLLAR_PAREN_SUBSHELL;
                    return DOLLAR_PAREN_TRUE;
                }
                break;
            default:
                advance(lexer);
                break;
        }
    }
    return DOLLAR_PAREN_FALSE;
}

// After the first character of a possible lone operand: true when a blank or the end follows, and
// then the end of the test or command, or a binary operator.
static bool scan_lone_operator_end(TSLexer *lexer) {
    if (lexer->eof(lexer)) {
        return true;
    }
    if (lexer->lookahead != ' ' && lexer->lookahead != '\t') {
        return false;
    }
    while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
        advance(lexer);
    }
    switch (lexer->lookahead) {
        case 0:
        case '\n':
        case ']':
        case '&':
        case '|':
        case ')':
        case ';':
        case '=':
        case '!':
        case '<':
        case '>':
            return true;
        case '-':
            advance(lexer);
            return iswalpha(lexer->lookahead);
        default:
            return false;
    }
}

static bool scan_tokens(Scanner *scanner, TSLexer *lexer, const bool *valid_symbols) {
    // set when the test-operator code has already consumed the first character of a glob (compix patch)
    bool glob_first_consumed = false;
    // set when scan_bare_dollar has run once in this call (compix patch)
    bool bare_dollar_tried = false;
    // set when the test-operator code has skipped a line continuation (compix patch)
    bool continued = false;
    bool symbols_after_blank[ERROR_RECOVERY + 1];
    if (valid_symbols[DOLLAR_PAREN_SUBSHELL] && !in_error_recovery(valid_symbols)) {
        switch (scan_dollar_paren_subshell(lexer, valid_symbols)) {
            case DOLLAR_PAREN_TRUE:
                return true;
            case DOLLAR_PAREN_FALSE:
                return false;
            case DOLLAR_PAREN_NONE_AFTER_BLANK:
                memcpy(symbols_after_blank, valid_symbols, sizeof(symbols_after_blank));
                symbols_after_blank[CONCAT] = false;
                symbols_after_blank[EXPANSION_CONCAT] = false;
                valid_symbols = symbols_after_blank;
                break;
            case DOLLAR_PAREN_NONE:
                break;
        }
    }
    // a[b[i]]: the name of a subscript inside a subscript index; only a name followed by `[` is one
    // (a[RANDOM%n] and a[x#] keep the word they were) (compix patch)
    if (valid_symbols[SUBSCRIPT_NAME] && !in_error_recovery(valid_symbols)) {
        while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
            skip(lexer);
        }
        if (iswalpha(lexer->lookahead) || lexer->lookahead == '_') {
            while (iswalnum(lexer->lookahead) || lexer->lookahead == '_') {
                advance(lexer);
            }
            lexer->mark_end(lexer);
            lexer->result_symbol = SUBSCRIPT_NAME;
            return lexer->lookahead == '[';
        }
    }
    // [ -e a[b]c ]: a ] with no blank before it, where the ] of a `[ ]` test could also end the
    // test, is part of the word when a word character follows it, or a blank and then the closing
    // ] ([ -f a[0-9] ]). [ -z "$x"] && y still ends the test there (compix patch)
    if (valid_symbols[CONCAT] && valid_symbols[TEST_CLOSE_MARKER] && lexer->lookahead == ']' &&
        !in_error_recovery(valid_symbols)) {
        lexer->mark_end(lexer);
        advance(lexer);
        bool word_bracket = false;
        if (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
            while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                advance(lexer);
            }
            word_bracket = lexer->lookahead == ']';
        } else {
            word_bracket = !(lexer->eof(lexer) || iswspace(lexer->lookahead) || lexer->lookahead == ';' ||
                             lexer->lookahead == '&' || lexer->lookahead == '|' || lexer->lookahead == ')' ||
                             lexer->lookahead == '<' || lexer->lookahead == '>');
        }
        lexer->result_symbol = CONCAT;
        return word_bracket;
    }
    if ((valid_symbols[CONCAT] || valid_symbols[EXPANSION_CONCAT]) && !in_error_recovery(valid_symbols)) {
        // Inside ${v:-pw ($x)} parentheses are plain text, so a part may be followed by one (compix patch).
        // ; & | < > are text there too (${out:+$out;}1), but only where the grammar says it is inside
        // ${ }: { echo ${x}; } also has a closing brace valid after the part.
        bool in_expansion_word = valid_symbols[CLOSING_BRACE];
        bool in_expansion_concat = valid_symbols[EXPANSION_CONCAT];
        enum TokenType concat_symbol = in_expansion_concat ? EXPANSION_CONCAT : CONCAT;
        if (!(lexer->lookahead == 0 || iswspace(lexer->lookahead) ||
              (!in_expansion_concat && (lexer->lookahead == '>' || lexer->lookahead == '<' ||
                                        lexer->lookahead == ';' || lexer->lookahead == '&' ||
                                        lexer->lookahead == '|')) ||
              (!in_expansion_word && (lexer->lookahead == ')' || lexer->lookahead == '(')) ||
              (lexer->lookahead == '}' && valid_symbols[CLOSING_BRACE]) ||
              (lexer->lookahead == ']' && valid_symbols[CLOSING_BRACKET]))) {
            lexer->result_symbol = concat_symbol;
            // a`b`c: outside backticks a backtick opens a substitution, which goes on the word; inside
            // them it is the closing one, which does not (compix patch; upstream guessed from the
            // character after the next backtick, so a`b`c was split into two words)
            // A pair holding only blanks ("a"`<newline>`"b") is the '``' joiner of the grammar instead.
            if (lexer->lookahead == '`') {
                if (valid_symbols[BACKTICK_CLOSE]) {
                    return false;
                }
                lexer->mark_end(lexer);
                advance(lexer);
                while (iswspace(lexer->lookahead)) {
                    advance(lexer);
                }
                return lexer->lookahead != '`' && !lexer->eof(lexer);
            }
            // strings w/ expansions that contains escaped quotes or
            // backslashes need this to return a concat
            if (lexer->lookahead == '\\') {
                lexer->mark_end(lexer);
                advance(lexer);
                if (lexer->lookahead == '"' || lexer->lookahead == '\'' || lexer->lookahead == '\\') {
                    return true;
                }
                // "a"*[\ \t]*: an escaped blank or tab goes on the word too, unless a blank or the end
                // follows it (case \ $(x)\  in keeps its `in`) (compix patch)
                if (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                    advance(lexer);
                    return !iswspace(lexer->lookahead) && !lexer->eof(lexer);
                }
                // a\ at the end of the input: the backslash is a literal part of the word (compix patch)
                if (lexer->eof(lexer)) {
                    return true;
                }
                // a\<newline> at the end of the input: the continuation is skipped, with the zero-width
                // token the end of the input needs (see the test-operator code below)
                if (valid_symbols[EOF_CONTINUATION]) {
                    if (lexer->lookahead == '\r') {
                        advance(lexer);
                    }
                    if (lexer->lookahead == '\n') {
                        advance(lexer);
                        if (lexer->eof(lexer)) {
                            lexer->mark_end(lexer);
                            lexer->result_symbol = EOF_CONTINUATION;
                            return true;
                        }
                    }
                }
            } else {
                return true;
            }
        }
        if (iswspace(lexer->lookahead) && valid_symbols[CLOSING_BRACE] && !valid_symbols[EXPANSION_WORD]) {
            lexer->result_symbol = concat_symbol;
            return true;
        }
    }

    if (valid_symbols[IMMEDIATE_DOUBLE_HASH] && !in_error_recovery(valid_symbols)) {
        // advance two # and ensure not } after
        if (lexer->lookahead == '#') {
            lexer->mark_end(lexer);
            advance(lexer);
            if (lexer->lookahead == '#') {
                advance(lexer);
                if (lexer->lookahead != '}') {
                    lexer->result_symbol = IMMEDIATE_DOUBLE_HASH;
                    lexer->mark_end(lexer);
                    return true;
                }
            }
        }
    }

    if (valid_symbols[EXTERNAL_EXPANSION_SYM_HASH] && !in_error_recovery(valid_symbols)) {
        if (lexer->lookahead == '#' || lexer->lookahead == '=' || lexer->lookahead == '!') {
            lexer->result_symbol = lexer->lookahead == '#'   ? EXTERNAL_EXPANSION_SYM_HASH
                                   : lexer->lookahead == '!' ? EXTERNAL_EXPANSION_SYM_BANG
                                                             : EXTERNAL_EXPANSION_SYM_EQUAL;
            advance(lexer);
            lexer->mark_end(lexer);
            while (lexer->lookahead == '#' || lexer->lookahead == '=' || lexer->lookahead == '!') {
                advance(lexer);
            }
            while (iswspace(lexer->lookahead)) {
                skip(lexer);
            }
            if (lexer->lookahead == '}') {
                return true;
            }
            return false;
        }
    }

    if (valid_symbols[EMPTY_VALUE]) {
        if (iswspace(lexer->lookahead) || lexer->eof(lexer) || lexer->lookahead == ';' || lexer->lookahead == '&') {
            lexer->result_symbol = EMPTY_VALUE;
            return true;
        }
    }

    if ((valid_symbols[HEREDOC_BODY_BEGINNING] || valid_symbols[SIMPLE_HEREDOC_BODY]) && scanner->heredocs.size > 0 &&
        !array_back(&scanner->heredocs)->started && !in_error_recovery(valid_symbols)) {
        return scan_heredoc_content(scanner, lexer, HEREDOC_BODY_BEGINNING, SIMPLE_HEREDOC_BODY);
    }

    if (valid_symbols[HEREDOC_END] && scanner->heredocs.size > 0) {
        Heredoc *heredoc = array_back(&scanner->heredocs);
        if (scan_heredoc_end_identifier(heredoc, lexer)) {
            array_delete(&heredoc->current_leading_word);
            array_delete(&heredoc->delimiter);
            array_pop(&scanner->heredocs);
            lexer->result_symbol = HEREDOC_END;
            return true;
        }
    }

    if (valid_symbols[HEREDOC_CONTENT] && scanner->heredocs.size > 0 && array_back(&scanner->heredocs)->started &&
        !in_error_recovery(valid_symbols)) {
        return scan_heredoc_content(scanner, lexer, HEREDOC_CONTENT, HEREDOC_END);
    }

    if (valid_symbols[HEREDOC_START] && !in_error_recovery(valid_symbols) && scanner->heredocs.size > 0) {
        return scan_heredoc_start(array_back(&scanner->heredocs), lexer);
    }

    if (valid_symbols[TEST_OPERATOR] && !valid_symbols[EXPANSION_WORD]) {
        while (iswspace(lexer->lookahead) && lexer->lookahead != '\n') {
            skip(lexer);
        }

        if (lexer->lookahead == '\\') {
            if (valid_symbols[EXTGLOB_PATTERN]) {
                goto extglob_pattern;
            }
            if (valid_symbols[REGEX_NO_SPACE]) {
                goto regex;
            }
            // advance, not skip: a backslash that ends the input is a word of its own. A skip below moves the
            // start of the token past the backslash again, so a continuation is still whitespace (compix patch)
            advance(lexer);

            if (lexer->eof(lexer)) {
                if (valid_symbols[LONE_BACKSLASH]) {
                    lexer->mark_end(lexer);
                    lexer->result_symbol = LONE_BACKSLASH;
                    return true;
                }
                return false;
            }

            if (lexer->lookahead == '\r') {
                skip(lexer);
                if (lexer->lookahead == '\n') {
                    skip(lexer);
                }
            } else if (lexer->lookahead == '\n') {
                skip(lexer);
            } else {
                return false;
            }
            continued = true;

            while (iswspace(lexer->lookahead)) {
                skip(lexer);
            }
        }

        // `echo a \<newline>` ends the input: the lexer generated for the grammar does not accept the end
        // after a skipped continuation, so a zero-width token stands for it (compix patch)
        if (continued && lexer->eof(lexer) && valid_symbols[EOF_CONTINUATION]) {
            lexer->result_symbol = EOF_CONTINUATION;
            return true;
        }

        if (lexer->lookahead == '\n' && !valid_symbols[NEWLINE]) {
            skip(lexer);

            while (iswspace(lexer->lookahead)) {
                skip(lexer);
            }
        }

        // [ -d / ]: one of / * % ^ ? = that is the whole word, an operand and not an operator. It is one
        // where a blank follows and then the end of the test or of the command, or a binary operator
        // ([ -n % ], [ * = x ]); [ -n = x ] still compares (compix patch).
        if (valid_symbols[LONE_OPERATOR] && !valid_symbols[REGEX_NO_SPACE] && !valid_symbols[EXTGLOB_PATTERN] &&
            !in_error_recovery(valid_symbols) && lexer->lookahead != 0 &&
            strchr("/*%^?=", lexer->lookahead) != NULL) {
            advance(lexer);
            lexer->mark_end(lexer);
            if (scan_lone_operator_end(lexer)) {
                lexer->result_symbol = LONE_OPERATOR;
                return true;
            }
            return false;
        }

        if (lexer->lookahead == '-') {
            advance(lexer);

            // `--` alone, after `time` or as the argument of a command named time: the end of time's options.
            // Anything longer (`--x`, `--${y}`) is no token of ours, and the lexer takes over from the start
            // of the word (compix patch)
            if (lexer->lookahead == '-' && valid_symbols[TIME_END_OPTIONS]) {
                lexer->mark_end(lexer);
                advance(lexer);
                if (lexer->lookahead == 0 || iswspace(lexer->lookahead)) {
                    lexer->mark_end(lexer);
                    lexer->result_symbol = TIME_END_OPTIONS;
                    return true;
                }
                return false;
            }

            bool advanced_once = false;
            // exactly `-p`: the option of `time`, which is not a test operator where `time` allows it (compix patch)
            bool dash_p = lexer->lookahead == 'p';
            uint32_t letters = 0;
            while (iswalpha(lexer->lookahead)) {
                advanced_once = true;
                letters++;
                advance(lexer);
            }

            if (iswspace(lexer->lookahead) && advanced_once) {
                lexer->mark_end(lexer);
                advance(lexer);
                if (lexer->lookahead == '}' && valid_symbols[CLOSING_BRACE]) {
                    if (valid_symbols[EXPANSION_WORD]) {
                        lexer->mark_end(lexer);
                        lexer->result_symbol = EXPANSION_WORD;
                        return true;
                    }
                    return false;
                }
                lexer->result_symbol = valid_symbols[TIME_OPTION] && dash_p && letters == 1 ? TIME_OPTION : TEST_OPERATOR;
                return true;
            }
            if (iswspace(lexer->lookahead) && valid_symbols[EXTGLOB_PATTERN]) {
                lexer->result_symbol = EXTGLOB_PATTERN;
                return true;
            }
            // [ "$a" = - ]: a lone minus is a word, not an empty regex that swallows it (compix patch).
            if (!advanced_once && iswspace(lexer->lookahead) && valid_symbols[REGEX_NO_SPACE]) {
                return false;
            }
            // [[ $c == -*= ]]: a glob that starts with a minus is a pattern, not `-` and `*=` (compix patch).
            // The `-` is consumed, and the glob code below marks the token end after it.
            if (valid_symbols[EXTGLOB_PATTERN] && !advanced_once &&
                (lexer->lookahead == '*' || lexer->lookahead == '?' || lexer->lookahead == '[')) {
                glob_first_consumed = true;
                goto extglob_pattern;
            }
        }

        if (valid_symbols[BARE_DOLLAR] && !in_error_recovery(valid_symbols)) {
            bare_dollar_tried = true;
            if (scan_bare_dollar(lexer)) {
                return true;
            }
        }
    }

    if ((valid_symbols[VARIABLE_NAME] || valid_symbols[FILE_DESCRIPTOR] || valid_symbols[HEREDOC_ARROW]) &&
        !valid_symbols[REGEX_NO_SLASH] && !in_error_recovery(valid_symbols)) {
        for (;;) {
            if ((lexer->lookahead == ' ' || lexer->lookahead == '\t' || lexer->lookahead == '\r' ||
                 (lexer->lookahead == '\n' && !valid_symbols[NEWLINE])) &&
                !valid_symbols[EXPANSION_WORD]) {
                skip(lexer);
            } else if (lexer->lookahead == '\\') {
                skip(lexer);

                if (lexer->eof(lexer)) {
                    lexer->mark_end(lexer);
                    lexer->result_symbol = VARIABLE_NAME;
                    return true;
                }

                if (lexer->lookahead == '\r') {
                    skip(lexer);
                }
                if (lexer->lookahead == '\n') {
                    skip(lexer);
                } else {
                    if (lexer->lookahead == '\\' && valid_symbols[EXPANSION_WORD]) {
                        goto expansion_word;
                    }
                    return false;
                }
            } else {
                break;
            }
        }

        // no '*', '@', '?', '-', '$', '0', '_'
        if (!valid_symbols[EXPANSION_WORD] &&
            (lexer->lookahead == '*' || lexer->lookahead == '@' || lexer->lookahead == '?' || lexer->lookahead == '-' ||
             lexer->lookahead == '0' || lexer->lookahead == '_')) {
            lexer->mark_end(lexer);
            advance(lexer);
            if (lexer->lookahead == '=' || lexer->lookahead == '[' || lexer->lookahead == ':' ||
                lexer->lookahead == '-' || lexer->lookahead == '%' || lexer->lookahead == '#' ||
                lexer->lookahead == '/') {
                return false;
            }
            if (valid_symbols[EXTGLOB_PATTERN] && iswspace(lexer->lookahead)) {
                lexer->mark_end(lexer);
                lexer->result_symbol = EXTGLOB_PATTERN;
                return true;
            }
        }

        if (valid_symbols[HEREDOC_ARROW] && lexer->lookahead == '<') {
            advance(lexer);
            if (lexer->lookahead == '<') {
                advance(lexer);
                if (lexer->lookahead == '-') {
                    advance(lexer);
                    Heredoc heredoc = heredoc_new();
                    heredoc.allows_indent = true;
                    array_push(&scanner->heredocs, heredoc);
                    lexer->result_symbol = HEREDOC_ARROW_DASH;
                } else if (lexer->lookahead == '<' || lexer->lookahead == '=') {
                    return false;
                } else {
                    Heredoc heredoc = heredoc_new();
                    array_push(&scanner->heredocs, heredoc);
                    lexer->result_symbol = HEREDOC_ARROW;
                }
                return true;
            }
            return false;
        }

        bool is_number = true;
        if (iswdigit(lexer->lookahead)) {
            advance(lexer);
        } else if (iswalpha(lexer->lookahead) || lexer->lookahead == '_') {
            is_number = false;
            advance(lexer);
        } else {
            if (lexer->lookahead == '{') {
                goto brace_start;
            }
            if (valid_symbols[EXPANSION_WORD]) {
                goto expansion_word;
            }
            if (valid_symbols[EXTGLOB_PATTERN]) {
                goto extglob_pattern;
            }
            return false;
        }

        for (;;) {
            if (iswdigit(lexer->lookahead)) {
                advance(lexer);
            } else if (iswalpha(lexer->lookahead) || lexer->lookahead == '_') {
                is_number = false;
                advance(lexer);
            } else {
                break;
            }
        }

        if (is_number && valid_symbols[FILE_DESCRIPTOR] && (lexer->lookahead == '>' || lexer->lookahead == '<')) {
            lexer->result_symbol = FILE_DESCRIPTOR;
            return true;
        }

        if (valid_symbols[VARIABLE_NAME]) {
            if (lexer->lookahead == '+') {
                lexer->mark_end(lexer);
                advance(lexer);
                if (lexer->lookahead == '=' || lexer->lookahead == ':' || valid_symbols[CLOSING_BRACE]) {
                    lexer->result_symbol = VARIABLE_NAME;
                    return true;
                }
                return false;
            }
            if (lexer->lookahead == '/') {
                return false;
            }
            // After an assignment prefix (V=3 a:b) a redirection may follow, so FILE_DESCRIPTOR is
            // valid there and these characters start a word, not an expansion operator (compix patch).
            bool in_command_word = valid_symbols[FILE_DESCRIPTOR] && !valid_symbols[CLOSING_BRACE];
            if (lexer->lookahead == '=' || lexer->lookahead == '[' ||
                (lexer->lookahead == ':' && !valid_symbols[CLOSING_BRACE] &&
                 !valid_symbols[OPENING_PAREN] && !in_command_word) || // TODO(amaanq): more cases for regular word chars but not variable
                                                   // names for function words, only handling : for now? #235
                (lexer->lookahead == '%' && !in_command_word) ||
                (lexer->lookahead == '#' && !is_number && !in_command_word) ||
                (lexer->lookahead == '@' && !in_command_word) ||
                (lexer->lookahead == '-' && valid_symbols[CLOSING_BRACE])) {
                lexer->mark_end(lexer);
                lexer->result_symbol = VARIABLE_NAME;
                return true;
            }

            if (lexer->lookahead == '?') {
                lexer->mark_end(lexer);
                advance(lexer);
                lexer->result_symbol = VARIABLE_NAME;
                return iswalpha(lexer->lookahead);
            }
        }

        // ${v:+a;b}: a word that starts like a name goes on as an expansion word (compix patch).
        if (valid_symbols[EXPANSION_WORD]) {
            goto expansion_word;
        }
        return false;
    }

    // a.$$ x: the first try has already advanced over one `$`; a second try would read the
    // next `$` as bare and swallow both (compix patch).
    if (valid_symbols[BARE_DOLLAR] && !bare_dollar_tried && !in_error_recovery(valid_symbols) && scan_bare_dollar(lexer)) {
        return true;
    }

regex:
    if ((valid_symbols[REGEX] || valid_symbols[REGEX_NO_SLASH] || valid_symbols[REGEX_NO_SPACE]) &&
        !in_error_recovery(valid_symbols)) {
        if (valid_symbols[REGEX] || valid_symbols[REGEX_NO_SPACE]) {
            while (iswspace(lexer->lookahead)) {
                skip(lexer);
            }
        }

        // [ a = \<newline> "b" ]: a line continuation is not the start of a regex (compix patch).
        bool pre_escape = false;
        if (valid_symbols[REGEX_NO_SPACE] && lexer->lookahead == '\\') {
            advance(lexer);
            if (lexer->lookahead == '\n' || lexer->lookahead == '\r') {
                // [[ $t =~ \<newline> ^x(.*) ]]: the regex is on the next line; the token takes the
                // continuation with it. A quoted operand there is not a regex (compix patch).
                if (lexer->lookahead == '\r') {
                    advance(lexer);
                }
                if (lexer->lookahead == '\n') {
                    advance(lexer);
                }
                while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
                    advance(lexer);
                }
                if (lexer->lookahead == '"' || lexer->lookahead == '\'' || lexer->lookahead == '\\' ||
                    iswspace(lexer->lookahead) || lexer->eof(lexer)) {
                    return false;
                }
            } else {
                pre_escape = true;
            }
        }

        // [[ $v =~ "git version "([^ ]*).* ]]: a regex may start with a quoted part when a group
        // follows it at once (compix patch).
        bool quoted_start = false;
        if (valid_symbols[REGEX_NO_SPACE] && !valid_symbols[REGEX] && !valid_symbols[REGEX_NO_SLASH] &&
            !pre_escape && lexer->lookahead == '"') {
            advance(lexer);
            while (lexer->lookahead != '"' && !lexer->eof(lexer)) {
                if (lexer->lookahead == '\\') {
                    advance(lexer);
                }
                advance(lexer);
            }
            if (lexer->eof(lexer)) {
                return false;
            }
            advance(lexer);
            if (lexer->lookahead != '(') {
                return false;
            }
            quoted_start = true;
        }

        if (quoted_start || (lexer->lookahead != '"' && lexer->lookahead != '\'') ||
            ((lexer->lookahead == '$' || lexer->lookahead == '\'') && valid_symbols[REGEX_NO_SLASH]) ||
            (lexer->lookahead == '\'' && valid_symbols[REGEX_NO_SPACE])) {
            typedef struct {
                bool done;
                bool advanced_once;
                bool found_non_alnumdollarunderdash;
                bool last_was_escape;
                bool in_single_quote;
                uint32_t paren_depth;
                uint32_t bracket_depth;
                uint32_t brace_depth;
            } State;

            if (lexer->lookahead == '$' && valid_symbols[REGEX_NO_SLASH]) {
                lexer->mark_end(lexer);
                advance(lexer);
                if (lexer->lookahead == '(') {
                    return false;
                }
            }

            lexer->mark_end(lexer);

            State state = {false, false, false, false, false, 0, 0, 0};
            bool in_double_quote = false;  // spaces inside "..." do not end an `=` pattern (compix patch)
            if (quoted_start) {
                state.found_non_alnumdollarunderdash = true;
                state.advanced_once = true;
            }
            if (pre_escape) {
                // the backslash was consumed above, the escaped character is part of the regex
                state.found_non_alnumdollarunderdash = true;
                state.advanced_once = true;
                if (!lexer->eof(lexer)) {
                    advance(lexer);
                    lexer->mark_end(lexer);
                }
            }
            while (!state.done) {
                if (state.in_single_quote) {
                    if (lexer->lookahead == '\'') {
                        state.in_single_quote = false;
                        advance(lexer);
                        lexer->mark_end(lexer);
                    } else if ((valid_symbols[REGEX_NO_SPACE] || valid_symbols[REGEX_NO_SLASH]) && !lexer->eof(lexer) &&
                               lexer->lookahead != '\\') {
                        // [ x = ']' ]: brackets inside quotes do not end the token; nor does a slash in
                        // ${u//'https://'/x} (compix patch)
                        advance(lexer);
                        state.advanced_once = true;
                        continue;
                    }
                }
                switch (lexer->lookahead) {
                    case '\\':
                        state.last_was_escape = true;
                        break;
                    case '\0':
                        return false;
                    case '(':
                        state.paren_depth++;
                        state.last_was_escape = false;
                        break;
                    case '[':
                        state.bracket_depth++;
                        state.last_was_escape = false;
                        break;
                    case '{':
                        if (!state.last_was_escape) {
                            state.brace_depth++;
                        }
                        state.last_was_escape = false;
                        break;
                    case ')':
                        if (state.paren_depth == 0) {
                            state.done = true;
                        }
                        state.paren_depth--;
                        state.last_was_escape = false;
                        break;
                    case ']':
                        if (state.bracket_depth == 0) {
                            // In ${v%]*} an unbalanced ] is part of the pattern (compix patch).
                            if (valid_symbols[REGEX] && !valid_symbols[REGEX_NO_SPACE] && valid_symbols[CLOSING_BRACE]) {
                                state.last_was_escape = false;
                                break;
                            }
                            state.done = true;
                        }
                        state.bracket_depth--;
                        state.last_was_escape = false;
                        break;
                    case '}':
                        if (state.brace_depth == 0) {
                            state.done = true;
                        }
                        state.brace_depth--;
                        state.last_was_escape = false;
                        break;
                    case '\'':
                        // ${c##\'}: an escaped quote is a literal (compix patch)
                        if (state.last_was_escape && !state.in_single_quote) {
                            state.last_was_escape = false;
                            break;
                        }
                        // Enter or exit a single-quoted string.
                        state.in_single_quote = !state.in_single_quote;
                        advance(lexer);
                        state.advanced_once = true;
                        state.last_was_escape = false;
                        continue;
                    default:
                        state.last_was_escape = false;
                        break;
                }

                // [[ ($a =~ b|c) ]]: the regex ends at the closing paren of the group around it, and
                // takes what it has read (upstream returned an empty token) (compix patch)
                if (state.done && valid_symbols[REGEX_NO_SPACE] && !valid_symbols[REGEX] &&
                    !valid_symbols[REGEX_NO_SLASH]) {
                    lexer->mark_end(lexer);
                    lexer->result_symbol = REGEX_NO_SPACE;
                    return state.found_non_alnumdollarunderdash;
                }

                if (!state.done) {
                    if (valid_symbols[REGEX]) {
                        bool was_space = !state.in_single_quote && iswspace(lexer->lookahead);
                        advance(lexer);
                        state.advanced_once = true;
                        if (!was_space || state.paren_depth > 0) {
                            lexer->mark_end(lexer);
                        }
                    } else if (valid_symbols[REGEX_NO_SLASH]) {
                        if (lexer->lookahead == '/') {
                            lexer->mark_end(lexer);
                            lexer->result_symbol = REGEX_NO_SLASH;
                            return state.advanced_once;
                        }
                        if (lexer->lookahead == '\\') {
                            advance(lexer);
                            state.advanced_once = true;
                            if (!lexer->eof(lexer) && lexer->lookahead != '[' && lexer->lookahead != '/') {
                                advance(lexer);
                                lexer->mark_end(lexer);
                            }
                        } else {
                            bool was_space = !state.in_single_quote && iswspace(lexer->lookahead);
                            advance(lexer);
                            state.advanced_once = true;
                            if (!was_space) {
                                lexer->mark_end(lexer);
                            }
                        }
                    } else if (valid_symbols[REGEX_NO_SPACE]) {
                        if (lexer->lookahead == '\\') {
                            state.found_non_alnumdollarunderdash = true;
                            advance(lexer);
                            if (!lexer->eof(lexer)) {
                                advance(lexer);
                            }
                        } else if (lexer->lookahead == '$') {
                            lexer->mark_end(lexer);
                            advance(lexer);
                            // do not parse a command
                            // substitution
                            if (lexer->lookahead == '(') {
                                return false;
                            }
                            // end $ always means regex, e.g.
                            // 99999999$
                            if (iswspace(lexer->lookahead)) {
                                lexer->result_symbol = REGEX_NO_SPACE;
                                lexer->mark_end(lexer);
                                return true;
                            }
                        } else {
                            bool was_space = !state.in_single_quote && !in_double_quote && iswspace(lexer->lookahead);
                            if (was_space && state.paren_depth == 0) {
                                lexer->mark_end(lexer);
                                lexer->result_symbol = REGEX_NO_SPACE;
                                return state.found_non_alnumdollarunderdash;
                            }
                            if (lexer->lookahead == '"' && !state.in_single_quote) {
                                in_double_quote = !in_double_quote;
                            }
                            if (!iswalnum(lexer->lookahead) && lexer->lookahead != '$' && lexer->lookahead != '-' &&
                                lexer->lookahead != '_') {
                                state.found_non_alnumdollarunderdash = true;
                            }
                            bool opens_bracket = lexer->lookahead == '[';
                            advance(lexer);
                            // [^]]* and []x]: a ] first in a bracket expression is a literal (compix patch)
                            if (opens_bracket) {
                                if (lexer->lookahead == '^') {
                                    advance(lexer);
                                }
                                if (lexer->lookahead == ']') {
                                    advance(lexer);
                                }
                            }
                        }
                    }
                }
            }

            lexer->result_symbol = valid_symbols[REGEX_NO_SLASH]   ? REGEX_NO_SLASH
                                   : valid_symbols[REGEX_NO_SPACE] ? REGEX_NO_SPACE
                                                                   : REGEX;
            if (valid_symbols[REGEX] && !state.advanced_once) {
                return false;
            }
            return true;
        }
    }

extglob_pattern:
    if (valid_symbols[EXTGLOB_PATTERN] && !in_error_recovery(valid_symbols)) {
        // first skip ws, then check for ? * + @ !
        while (iswspace(lexer->lookahead)) {
            skip(lexer);
        }

        if (lexer->lookahead == '?' || lexer->lookahead == '*' || lexer->lookahead == '+' || lexer->lookahead == '@' ||
            lexer->lookahead == '!' || lexer->lookahead == '-' || lexer->lookahead == ')' || lexer->lookahead == '\\' ||
            lexer->lookahead == '.' || lexer->lookahead == '[' ||
            // the `]` after a quoted part: *["$b"] (compix patch)
            lexer->lookahead == ']' || (iswalpha(lexer->lookahead))) {
            if (lexer->lookahead == '\\') {
                advance(lexer);
                if ((iswspace(lexer->lookahead) || lexer->lookahead == '"') && lexer->lookahead != '\r' &&
                    lexer->lookahead != '\n') {
                    advance(lexer);
                } else {
                    return false;
                }
            }

            if (lexer->lookahead == ')' && scanner->last_glob_paren_depth == 0) {
                lexer->mark_end(lexer);
                advance(lexer);

                if (iswspace(lexer->lookahead)) {
                    return false;
                }
            }

            lexer->mark_end(lexer);
            bool was_non_alpha = !iswalpha(lexer->lookahead);
            if (!glob_first_consumed && lexer->lookahead != '[') {
                // no esac
                if (lexer->lookahead == 'e') {
                    lexer->mark_end(lexer);
                    advance(lexer);
                    if (lexer->lookahead == 's') {
                        advance(lexer);
                        if (lexer->lookahead == 'a') {
                            advance(lexer);
                            if (lexer->lookahead == 'c') {
                                advance(lexer);
                                if (iswspace(lexer->lookahead)) {
                                    return false;
                                }
                            }
                        }
                    }
                } else {
                    advance(lexer);
                }
            }

            // -\w is just a word, find something else special
            if (lexer->lookahead == '-') {
                lexer->mark_end(lexer);
                advance(lexer);
                while (iswalnum(lexer->lookahead)) {
                    advance(lexer);
                }

                if (lexer->lookahead == ')' || lexer->lookahead == '\\' || lexer->lookahead == '.') {
                    return false;
                }
                lexer->mark_end(lexer);
            }

            // case item -) or *)
            if (lexer->lookahead == ')' && scanner->last_glob_paren_depth == 0) {
                lexer->mark_end(lexer);
                advance(lexer);
                // the `)` ends the pattern whatever follows it, `*)echo` too (compix patch)
                lexer->result_symbol = EXTGLOB_PATTERN;
                return was_non_alpha;
            }

            if (iswspace(lexer->lookahead)) {
                lexer->mark_end(lexer);
                lexer->result_symbol = EXTGLOB_PATTERN;
                scanner->last_glob_paren_depth = 0;
                return true;
            }

            if (lexer->lookahead == '$') {
                lexer->mark_end(lexer);
                advance(lexer);
                if (lexer->lookahead == '{' || lexer->lookahead == '(') {
                    lexer->result_symbol = EXTGLOB_PATTERN;
                    return true;
                }
            }

            if (lexer->lookahead == '|') {
                lexer->mark_end(lexer);
                advance(lexer);
                lexer->result_symbol = EXTGLOB_PATTERN;
                return true;
            }

            if (!iswalnum(lexer->lookahead) && lexer->lookahead != '(' && lexer->lookahead != '"' &&
                lexer->lookahead != '[' && lexer->lookahead != '?' && lexer->lookahead != '/' &&
                lexer->lookahead != '\\' && lexer->lookahead != '_' && lexer->lookahead != '*' &&
                lexer->lookahead != '\'' &&
                // *.@(a|b), *@(a|b), x+(a): a glob prefix before the extended group (compix patch)
                lexer->lookahead != '.' && lexer->lookahead != '@') {
                return false;
            }

            typedef struct {
                bool done;
                bool saw_non_alphadot;
                uint32_t paren_depth;
                uint32_t bracket_depth;
                uint32_t brace_depth;
            } State;

            State state = {false, was_non_alpha, scanner->last_glob_paren_depth, 0, 0};
            while (!state.done) {
                switch (lexer->lookahead) {
                    case '\0':
                        return false;
                    case '(':
                        state.paren_depth++;
                        break;
                    case '[':
                        state.bracket_depth++;
                        break;
                    case '{':
                        state.brace_depth++;
                        break;
                    case ')':
                        if (state.paren_depth == 0) {
                            state.done = true;
                        }
                        state.paren_depth--;
                        break;
                    case ']':
                        if (state.bracket_depth == 0) {
                            state.done = true;
                        }
                        state.bracket_depth--;
                        break;
                    case '}':
                        if (state.brace_depth == 0) {
                            state.done = true;
                        }
                        state.brace_depth--;
                        break;
                }

                if (lexer->lookahead == '|') {
                    lexer->mark_end(lexer);
                    advance(lexer);
                    if (state.paren_depth == 0 && state.bracket_depth == 0 && state.brace_depth == 0) {
                        lexer->result_symbol = EXTGLOB_PATTERN;
                        return true;
                    }
                    // @(a|[12]>): the character after `|` still opens or closes a group (compix patch)
                    continue;
                }

                if (!state.done) {
                    bool was_space = iswspace(lexer->lookahead);
                    if (lexer->lookahead == '$') {
                        lexer->mark_end(lexer);
                        if (!iswalpha(lexer->lookahead) && lexer->lookahead != '.' && lexer->lookahead != '\\') {
                            state.saw_non_alphadot = true;
                        }
                        advance(lexer);
                        if (lexer->lookahead == '(' || lexer->lookahead == '{') {
                            lexer->result_symbol = EXTGLOB_PATTERN;
                            scanner->last_glob_paren_depth = state.paren_depth;
                            return state.saw_non_alphadot;
                        }
                    }
                    if (was_space) {
                        lexer->mark_end(lexer);
                        lexer->result_symbol = EXTGLOB_PATTERN;
                        scanner->last_glob_paren_depth = 0;
                        return state.saw_non_alphadot;
                    }
                    // a quoted part ends the glob part: ?*' '?* (compix patch: upstream only stops at ")
                    if (lexer->lookahead == '"' ||
                        (lexer->lookahead == '\'' && state.bracket_depth == 0 && state.paren_depth == 0)) {
                        lexer->mark_end(lexer);
                        lexer->result_symbol = EXTGLOB_PATTERN;
                        scanner->last_glob_paren_depth = 0;
                        return state.saw_non_alphadot;
                    }
                    if (lexer->lookahead == '\'' && state.bracket_depth > 0) {
                        // *[*_')']: a single-quoted part inside a bracket expression is text, so a
                        // quoted ) or ] does not end the pattern (compix patch)
                        advance(lexer);
                        while (lexer->lookahead != '\'' && lexer->lookahead != '\0' && !lexer->eof(lexer)) {
                            advance(lexer);
                        }
                        if (lexer->lookahead != '\'') {
                            return false;
                        }
                        advance(lexer);
                        state.saw_non_alphadot = true;
                        lexer->mark_end(lexer);
                        continue;
                    }
                    if (lexer->lookahead == '\\') {
                        if (!iswalpha(lexer->lookahead) && lexer->lookahead != '.' && lexer->lookahead != '\\') {
                            state.saw_non_alphadot = true;
                        }
                        advance(lexer);
                        if (iswspace(lexer->lookahead) || lexer->lookahead == '"' || lexer->lookahead == '\'') {
                            advance(lexer);
                        } else if (lexer->lookahead == ']' || lexer->lookahead == ')' || lexer->lookahead == '}' ||
                                   lexer->lookahead == '[' || lexer->lookahead == '(' || lexer->lookahead == '{' ||
                                   lexer->lookahead == '|' || lexer->lookahead == '\\') {
                            // *\]) and *\[x\]: an escaped bracket or paren is text, not a group, and *\\)
                            // ends in an escaped backslash, not an escaped paren (compix patch)
                            state.saw_non_alphadot = true;
                            advance(lexer);
                        }
                    } else {
                        if (!iswalpha(lexer->lookahead) && lexer->lookahead != '.' && lexer->lookahead != '\\') {
                            state.saw_non_alphadot = true;
                        }
                        advance(lexer);
                    }
                    if (!was_space) {
                        lexer->mark_end(lexer);
                    }
                }
            }

            lexer->result_symbol = EXTGLOB_PATTERN;
            scanner->last_glob_paren_depth = 0;
            return state.saw_non_alphadot;
        }
        scanner->last_glob_paren_depth = 0;

        return false;
    }

expansion_word:
    if (valid_symbols[EXPANSION_WORD]) {
        bool advanced_once = false;
        bool advance_once_space = false;
        for (;;) {
            if (lexer->lookahead == '\"') {
                return false;
            }
            if (lexer->lookahead == '$') {
                lexer->mark_end(lexer);
                advance(lexer);
                if (lexer->lookahead == '{' || lexer->lookahead == '(' || lexer->lookahead == '\'' ||
                    iswalnum(lexer->lookahead)) {
                    lexer->result_symbol = EXPANSION_WORD;
                    return advanced_once;
                }
                advanced_once = true;
            }

            if (lexer->lookahead == '}') {
                lexer->mark_end(lexer);
                lexer->result_symbol = EXPANSION_WORD;
                return advanced_once || advance_once_space;
            }

            if (lexer->lookahead == '(' && !(advanced_once || advance_once_space)) {
                lexer->mark_end(lexer);
                advance(lexer);
                while (lexer->lookahead != ')' && !lexer->eof(lexer)) {
                    // if we find a $( or ${ assume this is valid and is
                    // a garbage concatenation of some weird word + an
                    // expansion
                    // I wonder where this can fail
                    if (lexer->lookahead == '$') {
                        lexer->mark_end(lexer);
                        advance(lexer);
                        if (lexer->lookahead == '{' || lexer->lookahead == '(' || lexer->lookahead == '\'' ||
                            iswalnum(lexer->lookahead)) {
                            lexer->result_symbol = EXPANSION_WORD;
                            return advanced_once;
                        }
                        advanced_once = true;
                    } else {
                        advanced_once = advanced_once || !iswspace(lexer->lookahead);
                        advance_once_space = advance_once_space || iswspace(lexer->lookahead);
                        advance(lexer);
                    }
                }
                lexer->mark_end(lexer);
                if (lexer->lookahead == ')') {
                    advanced_once = true;
                    advance(lexer);
                    lexer->mark_end(lexer);
                    if (lexer->lookahead == '}') {
                        return false;
                    }
                } else {
                    return false;
                }
            }

            if (lexer->lookahead == '\'') {
                return false;
            }

            if (lexer->eof(lexer)) {
                return false;
            }
            advanced_once = advanced_once || !iswspace(lexer->lookahead);
            advance_once_space = advance_once_space || iswspace(lexer->lookahead);
            advance(lexer);
        }
    }

brace_start:
    if (valid_symbols[BRACE_START] && !in_error_recovery(valid_symbols)) {
        while (iswspace(lexer->lookahead)) {
            skip(lexer);
        }

        if (lexer->lookahead != '{') {
            return false;
        }

        advance(lexer);
        lexer->mark_end(lexer);

        while (isdigit(lexer->lookahead)) {
            advance(lexer);
        }

        if (lexer->lookahead != '.') {
            return false;
        }
        advance(lexer);

        if (lexer->lookahead != '.') {
            return false;
        }
        advance(lexer);

        while (isdigit(lexer->lookahead)) {
            advance(lexer);
        }

        if (lexer->lookahead != '}') {
            return false;
        }

        lexer->result_symbol = BRACE_START;
        return true;
    }

    return false;
}

// Inside backticks a comment ends at the closing backtick, because bash cuts the backtick body out
// first: echo `echo hey # comment` there. The grammar makes the closing backtick valid only inside a
// backtick body, so the scanner keeps no state of its own for it: state would stay set after an
// error inside the body and spoil the rest of the file (compix patch).
static bool scan(Scanner *scanner, TSLexer *lexer, const bool *valid_symbols) {
    if (in_error_recovery(valid_symbols)) {
        return scan_tokens(scanner, lexer, valid_symbols);
    }
    if (valid_symbols[BACKTICK_ENTER]) {
        lexer->result_symbol = BACKTICK_ENTER;
        return true;
    }
    bool symbols_after_blank[ERROR_RECOVERY + 1];
    if (valid_symbols[BACKTICK_CLOSE]) {
        bool skipped = false;
        while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
            skip(lexer);
            skipped = true;
        }
        if (lexer->lookahead == '`') {
            advance(lexer);
            lexer->result_symbol = BACKTICK_CLOSE;
            return true;
        }
        // A # starts a comment after a blank, or where no word part could continue (right after the
        // opening backtick or a ;), not inside a word as in a#b.
        if (lexer->lookahead == '#' &&
            (skipped || !(valid_symbols[CONCAT] || valid_symbols[EXPANSION_CONCAT]))) {
            while (lexer->lookahead != '\n' && lexer->lookahead != '`' && !lexer->eof(lexer)) {
                advance(lexer);
            }
            lexer->mark_end(lexer);
            lexer->result_symbol = BACKTICK_COMMENT;
            return true;
        }
        if (skipped) {
            // a blank was skipped, so nothing can be concatenated to the previous token any more
            memcpy(symbols_after_blank, valid_symbols, sizeof(symbols_after_blank));
            symbols_after_blank[CONCAT] = false;
            symbols_after_blank[EXPANSION_CONCAT] = false;
            valid_symbols = symbols_after_blank;
        }
    }
    return scan_tokens(scanner, lexer, valid_symbols);
}

void *tree_sitter_bash_external_scanner_create() {
    Scanner *scanner = calloc(1, sizeof(Scanner));
    array_init(&scanner->heredocs);
    return scanner;
}

bool tree_sitter_bash_external_scanner_scan(void *payload, TSLexer *lexer, const bool *valid_symbols) {
    Scanner *scanner = (Scanner *)payload;
    return scan(scanner, lexer, valid_symbols);
}

unsigned tree_sitter_bash_external_scanner_serialize(void *payload, char *state) {
    Scanner *scanner = (Scanner *)payload;
    return serialize(scanner, state);
}

void tree_sitter_bash_external_scanner_deserialize(void *payload, const char *state, unsigned length) {
    Scanner *scanner = (Scanner *)payload;
    deserialize(scanner, state, length);
}

void tree_sitter_bash_external_scanner_destroy(void *payload) {
    Scanner *scanner = (Scanner *)payload;
    for (size_t i = 0; i < scanner->heredocs.size; i++) {
        Heredoc *heredoc = array_get(&scanner->heredocs, i);
        array_delete(&heredoc->current_leading_word);
        array_delete(&heredoc->delimiter);
    }
    array_delete(&scanner->heredocs);
    free(scanner);
}
