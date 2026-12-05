/**
 * @file Bash grammar for tree-sitter
 * @author Max Brunsfeld <maxbrunsfeld@gmail.com>
 * @author Amaan Qureshi <amaanq12@gmail.com>
 * @license MIT
 */

/// <reference types="tree-sitter-cli/dsl" />
// @ts-check

const SPECIAL_CHARACTERS = [
  '\'', '"',
  '<', '>',
  '{', '}',
  '\\[', '\\]',
  '(', ')',
  '`', '$',
  '|', '&', ';',
  '\\',
  '\\s',
];

const PREC = {
  UPDATE: 0,
  ASSIGN: 1,
  TERNARY: 2,
  LOGICAL_OR: 3,
  LOGICAL_AND: 4,
  BITWISE_OR: 5,
  BITWISE_XOR: 6,
  BITWISE_AND: 7,
  EQUALITY: 8,
  COMPARE: 9,
  TEST: 10,
  UNARY: 11,
  SHIFT: 12,
  ADD: 13,
  MULTIPLY: 14,
  EXPONENT: 15,
  NEGATE: 16,
  PREFIX: 17,
  POSTFIX: 18,
};

// The body and trailing redirect of a function definition, shared by function_definition and
// _negated_function_definition (compix patch)
function functionTail($) {
  return [
    field(
      'body',
      choice(
        $.compound_statement,
        $.subshell,
        $.test_command,
        $.if_statement,
        // any compound command is a function body (POSIX XCU 2.9.5, bash parse.y function_body)
        $.while_statement,
        $.for_statement,
        $.c_style_for_statement,
        $.case_statement,
      ),
    ),
    field('redirect', optional($._redirect)),
  ];
}

module.exports = grammar({
  name: 'bash',

  conflicts: $ => [
    [$._expression, $.command_name],
    [$.command, $.variable_assignments],
    [$.redirected_statement, $.command],
    [$.redirected_statement],
    [$.redirected_statement, $.list, $.command],
    [$.redirected_statement, $.command_substitution],
    [$.function_definition, $.command_name],
    // ! f() { :; }: the same word-then-( choice, after !
    [$._negated_function_definition, $.command_name],
    // time x: the keyword, or the command named time after a pipe (compix patch)
    [$.timed_pipeline, $.command_name],
    // time x=1 <f: the body of a timed pipeline reads like a statement (compix patch)
    [$.redirected_statement, $._timed_body, $.command],
    [$.pipeline],
    // for ... done 3<<<x reads as either redirected_statement form (compix patch)
    [$.herestring_redirect, $._numbered_herestring_redirect],
  ],

  inline: $ => [
    $._statement,
    $._redirectable_statement,
    $._terminator,
    $._literal,
    $._terminated_statement,
    $._primary_expression,
    $._simple_variable_name,
    $._multiline_variable_name,
    $._special_variable_name,
    $._c_word,
    $._statement_not_subshell,
    $._redirect,
  ],

  externals: $ => [
    $.heredoc_start,
    $.simple_heredoc_body,
    $._heredoc_body_beginning,
    $.heredoc_content,
    $.heredoc_end,
    $.file_descriptor,
    $._empty_value,
    $._concat,
    $.variable_name, // Variable name followed by an operator like '=' or '+='
    $.test_operator,
    $.regex,
    $._regex_no_slash,
    $._regex_no_space,
    $._expansion_word,
    $.extglob_pattern,
    $._bare_dollar,
    $._brace_start,
    $._immediate_double_hash,
    $._external_expansion_sym_hash,
    $._external_expansion_sym_bang,
    $._external_expansion_sym_equal,
    '}',
    ']',
    '<<',
    '<<-',
    /\n/,
    '(',
    'esac',
    $._expansion_concat,
    $._backtick_enter,
    $._backtick_close,
    // the scanner returns a comment itself inside backticks, where it ends at the closing backtick
    $.comment,
    $._subscript_name,
    $._test_close_marker,
    $._dollar_paren_subshell,
    $._lone_operator,
    $._time_option,
    $._time_end_options,
    $._lone_backslash,
    $._eof_continuation,
    $.__error_recovery,
  ],

  extras: $ => [
    $.comment,
    /\s/,
    /\\\r?\n/,
    /\\( |\t|\v|\f)/,
  ],

  supertypes: $ => [
    $._statement,
    $._expression,
    $._primary_expression,
  ],

  word: $ => $.word,

  rules: {
    // The generated lexer skips a line continuation as whitespace and then does not accept the end of the
    // input, so `echo a \<newline>` at the end of the file was an ERROR; the scanner returns this
    // zero-width token there instead (compix patch)
    program: $ => seq(optional($._statements), optional($._eof_continuation)),

    _statements: $ => prec(1, seq(
      repeat(seq(
        $._statement,
        $._terminator,
      )),
      $._statement,
      optional($._terminator),
    )),

    _terminated_statement: $ => choice(
      $._statements_terminated,
      // while case $x in a) ;; esac do, if (true) then, do { x; } done: bash reads a reserved word
      // right after a compound command closes, with no ; or newline before it. Both choices share
      // _statements_terminated so the parser does not fork at the start of every body (compix patch)
      seq(optional($._statements_terminated), $._unterminated_compound),
    ),

    _statements_terminated: $ => repeat1(seq(
      $._statement,
      $._terminator,
    )),

    // [[ ]] and [ ] share test_command, so `[ x ] then`, which bash rejects, is accepted too.
    _unterminated_compound: $ => choice(
      $.subshell,
      $.compound_statement,
      $.test_command,
      $.case_statement,
      $.if_statement,
      $.while_statement,
      $.for_statement,
      $.c_style_for_statement,
    ),

    // Statements

    _statement: $ => choice(
      $._statement_not_subshell,
      $.subshell,
    ),

    _statement_not_subshell: $ => choice(
      $.redirected_statement,
      $.variable_assignment,
      $.variable_assignments,
      $.command,
      $.declaration_command,
      $.unset_command,
      $.test_command,
      $.negated_command,
      $.for_statement,
      $.c_style_for_statement,
      $.while_statement,
      $.if_statement,
      $.case_statement,
      $.pipeline,
      $.list,
      $.compound_statement,
      $.function_definition,
      $.timed_pipeline,
    ),

    _statement_not_pipeline: $ => prec(1, choice(
      $.redirected_statement,
      $.variable_assignment,
      $.variable_assignments,
      $.command,
      $.declaration_command,
      $.unset_command,
      $.test_command,
      $.negated_command,
      $.for_statement,
      $.c_style_for_statement,
      $.while_statement,
      $.if_statement,
      $.case_statement,
      // no list: a | b | c && d is (a | b | c) && d; a list is not an operand of a pipeline (compix patch)
      $.compound_statement,
      $.function_definition,
      $.subshell,
    )),

    redirected_statement: $ => prec.dynamic(-1, prec.right(-1, choice(
      // X=1 >file: one assignment, then redirections (compix patch)
      prec(1, seq(
        field('body', $.variable_assignment),
        field('redirect', repeat1($.file_redirect)),
      )),
      seq(
        field('body', $._redirectable_statement),
        field('redirect', seq(
          repeat1(choice(
            $.file_redirect,
            $.heredoc_redirect,
            // cat 10<<<x: after a command a numbered here-string is read here, since the
            // number ends the command (compix patch)
            alias($._numbered_herestring_redirect, $.herestring_redirect),
          )),
          // cat > f <<< "$x": here-strings after the redirections (compix patch)
          repeat($.herestring_redirect),
        )),
      ),
      seq(
        // (cmd) <<< x, { cmd; } <<< x, for and case too (compix patch; upstream only if and while)
        field('body', choice(
          $.if_statement,
          $.while_statement,
          $.subshell,
          $.compound_statement,
          $.for_statement,
          $.c_style_for_statement,
          $.case_statement,
        )),
        $.herestring_redirect,
      ),
      field('redirect', repeat1($._redirect)),
      // <<EOF cat, <<-EOF echo "x": a heredoc before the command name holds the rest of its line, as
      // after a command (compix patch)
      seq(field('redirect', repeat($._redirect)), field('redirect', $.heredoc_redirect)),
      $.herestring_redirect,
    ))),

    // The body of a redirected statement is never a timed pipeline: in `time x >f` the redirection belongs
    // to x, inside the timed pipeline, and after a pipe `time` is not a reserved word (compix patch)
    _redirectable_statement: $ => choice(
      $.redirected_statement,
      $.variable_assignment,
      $.variable_assignments,
      $.command,
      $.declaration_command,
      $.unset_command,
      $.test_command,
      $.negated_command,
      $.for_statement,
      $.c_style_for_statement,
      $.while_statement,
      $.if_statement,
      $.case_statement,
      $.pipeline,
      $.list,
      $.compound_statement,
      $.function_definition,
      $.subshell,
    ),

    for_statement: $ => seq(
      choice('for', 'select'),
      field('variable', $._simple_variable_name),
      choice(
        seq(
          optional(seq(
            'in',
            field('value', repeat1(choice($._literal, $._extglob_word))),
          )),
          $._terminator,
          // for n in a; { :; }: a { } body after the terminator is a bash extension (compix patch)
          field('body', choice($.do_group, alias($._brace_group, $.compound_statement))),
        ),
        // for i do ...: the list defaults to "$@", and `do` may follow at once (compix patch)
        field('body', $.do_group),
      ),
    ),

    // The { } form of compound_statement, alone: for and select take no (( )) body (compix patch)
    _brace_group: $ => seq(
      '{',
      optional($._terminated_statement),
      token(prec(-1, '}')),
    ),

    c_style_for_statement: $ => seq(
      'for',
      '((',
      choice($._for_body),
      '))',
      optional(';'),
      field('body', choice(
        $.do_group,
        $.compound_statement,
      )),
    ),
    _for_body: $ => seq(
      field('initializer', commaSep($._c_expression)),
      $._c_terminator,
      field('condition', commaSep($._c_expression)),
      $._c_terminator,
      field('update', commaSep($._c_expression)),
    ),

    _c_expression: $ => choice(
      $._c_expression_not_assignment,
      alias($._c_variable_assignment, $.variable_assignment),
    ),
    _c_expression_not_assignment: $ => choice(
      $._c_word,
      $.simple_expansion,
      $.expansion,
      $.number,
      $.string,
      alias($._c_unary_expression, $.unary_expression),
      alias($._c_binary_expression, $.binary_expression),
      alias($._c_postfix_expression, $.postfix_expression),
      alias($._c_parenthesized_expression, $.parenthesized_expression),
      $.command_substitution,
    ),

    _c_variable_assignment: $ => seq(
      field('name', alias($._c_word, $.variable_name)),
      '=',
      field('value', $._c_expression),
    ),
    _c_unary_expression: $ => prec(PREC.PREFIX, seq(
      field('operator', choice('++', '--')),
      $._c_expression_not_assignment,
    )),
    _c_binary_expression: $ => {
      const table = [
        [choice('+=', '-=', '*=', '/=', '%=', '**=', '<<=', '>>=', '&=', '^=', '|='), PREC.UPDATE],
        [choice('||', '-o'), PREC.LOGICAL_OR],
        [choice('&&', '-a'), PREC.LOGICAL_AND],
        ['|', PREC.BITWISE_OR],
        ['^', PREC.BITWISE_XOR],
        ['&', PREC.BITWISE_AND],
        [choice('==', '!='), PREC.EQUALITY],
        [choice('<', '>', '<=', '>='), PREC.COMPARE],
        [choice('<<', '>>'), PREC.SHIFT],
        [choice('+', '-'), PREC.ADD],
        [choice('*', '/', '%'), PREC.MULTIPLY],
        ['**', PREC.EXPONENT],
      ];

      return choice(...table.map(([operator, precedence]) => {
        // @ts-ignore
        return prec[operator === '**' ? 'right' : 'left'](precedence, seq(
          field('left', $._c_expression_not_assignment),
          // @ts-ignore
          field('operator', operator),
          field('right', $._c_expression_not_assignment),
        ));
      }));
    },
    _c_postfix_expression: $ => prec(PREC.POSTFIX, seq(
      $._c_expression_not_assignment,
      field('operator', choice('++', '--')),
    )),
    _c_parenthesized_expression: $ => seq(
      '(',
      commaSep1($._c_expression),
      ')',
    ),
    _c_word: $ => alias(/[a-zA-Z_][a-zA-Z0-9_]*/, $.word),

    while_statement: $ => seq(
      choice('while', 'until'),
      field('condition', $._terminated_statement),
      field('body', $.do_group),
    ),

    do_group: $ => seq(
      'do',
      optional($._terminated_statement),
      'done',
    ),

    if_statement: $ => seq(
      'if',
      field('condition', $._terminated_statement),
      'then',
      optional($._terminated_statement),
      repeat($.elif_clause),
      optional($.else_clause),
      'fi',
    ),

    elif_clause: $ => seq(
      'elif',
      $._terminated_statement,
      'then',
      optional($._terminated_statement),
    ),

    else_clause: $ => seq(
      'else',
      optional($._terminated_statement),
    ),

    case_statement: $ => seq(
      'case',
      field('value', $._literal),
      optional($._terminator),
      'in',
      optional($._terminator),
      optional(seq(
        repeat($.case_item),
        alias($.last_case_item, $.case_item),
      )),
      'esac',
    ),

    case_item: $ => seq(
      choice(
        seq(
          optional('('),
          field('value', choice($._literal, $._extglob_blob)),
          repeat(seq('|', field('value', choice($._literal, $._extglob_blob)))),
          ')',
        ),
      ),
      optional($._statements),
      prec(1, choice(
        field('termination', ';;'),
        field('fallthrough', choice(';&', ';;&')),
      )),
    ),

    last_case_item: $ => seq(
      optional('('),
      field('value', choice($._literal, $._extglob_blob)),
      repeat(seq('|', field('value', choice($._literal, $._extglob_blob)))),
      ')',
      optional($._statements),
      optional(prec(1, choice(
        field('termination', ';;'),
        field('fallthrough', choice(';&', ';;&')),
      ))),
    ),

    function_definition: $ => prec.right(seq(
      choice(
        seq(
          'function',
          field('name', $.word),
          optional(seq('(', ')')),
        ),
        seq(
          // unset() { ...; }, export() { ...; }: a function may take the name of a
          // declaration builtin, which the grammar has as keywords (compix patch).
          field('name', choice($.word, alias(
            choice('declare', 'typeset', 'export', 'readonly', 'local', 'unset', 'unsetenv'),
            $.word,
          ))),
          '(', ')',
        ),
      ),
      ...functionTail($),
    )),

    // ! f() { :; }: after ! the names of the declaration builtins stay out, since `! declare -f x` is
    // a command and the keyword token would win over the word (compix patch)
    _negated_function_definition: $ => prec.right(seq(
      choice(
        seq(
          'function',
          field('name', $.word),
          optional(seq('(', ')')),
        ),
        seq(field('name', $.word), '(', ')'),
      ),
      ...functionTail($),
    )),

    compound_statement: $ => choice(
      $._brace_group,
      seq(
        '((',
        // (( )) and (()): bash takes the raw text of the command, which may be empty (compix patch)
        optional(seq(
          repeat(
            seq(
              $._arithmetic_expression,
              ',',
            ),
          ),
          $._arithmetic_expression,
        )),
        '))'),
    ),

    subshell: $ => seq(
      '(',
      $._statements,
      ')',
    ),

    pipeline: $ => prec.right(seq(
      $._statement_not_pipeline,
      repeat1(seq(
        choice('|', '|&'),
        $._statement_not_pipeline,
      )),
    )),

    list: $ => prec.left(-1, seq(
      $._statement,
      choice('&&', '||'),
      $._statement,
    )),

    // Commands

    negated_command: $ => seq(
      '!',
      choice(
        prec(2, $.command),
        prec(1, $.variable_assignment),
        // if ! A=1 B=2; then (compix patch)
        prec(1, $.variable_assignments),
        $.test_command,
        $.subshell,
        // POSIX allows ! before any pipeline, so before every compound
        // command too (compix patch; upstream accepts only the above).
        $.compound_statement,
        $.case_statement,
        $.if_statement,
        $.while_statement,
        $.for_statement,
        // ! for ((;;)) ...; ! f() { :; }: a function definition is a command to bash (compix patch)
        $.c_style_for_statement,
        alias($._negated_function_definition, $.function_definition),
        // ! time x
        $.timed_pipeline,
      ),
    ),

    // time [-p] [--] [pipeline]: `time` is a reserved word at the start of a pipeline, so what follows it is
    // a whole pipeline, any compound command or definition included, and `time` alone times an empty
    // command (parse.y: timespec, pipeline_command). Elsewhere `time` stays an ordinary word (compix patch)
    timed_pipeline: $ => prec.dynamic(2, prec.right(seq(
      'time',
      optional(choice(alias($._time_option, '-p'), '-p')),
      optional(alias($._time_end_options, '--')),
      optional($._timed_body),
    ))),

    _timed_body: $ => choice(
      $.redirected_statement,
      $.variable_assignment,
      $.variable_assignments,
      $.command,
      $.declaration_command,
      $.unset_command,
      $.test_command,
      $.negated_command,
      $.for_statement,
      $.c_style_for_statement,
      $.while_statement,
      $.if_statement,
      $.case_statement,
      $.pipeline,
      $.compound_statement,
      $.function_definition,
      $.subshell,
      $.timed_pipeline,
    ),

    test_command: $ => seq(
      choice(
        // [ -e a[b]c ]: the scanner reads an adjacent ] as part of the word where the ] of a `[ ]`
        // test could close; _test_close_marker is never produced, it only tells the scanner it is in
        // that state (compix patch)
        seq('[', optional(choice(
          // [ "$a" -eq 1 2>/dev/null ]: redirections are words of the `[` command, so they may
          // follow the operands; only numbered ones, since a bare < or > is the comparison
          // operator there (compix patch)
          seq($._expression, repeat(field('redirect', alias($._numbered_file_redirect, $.file_redirect)))),
          $.redirected_statement,
        )), choice(']', $._test_close_marker)),
        seq(
          '[[',
          $._expression,
          ']]',
        ),
      ),
    ),

    declaration_command: $ => prec.left(seq(
      choice('declare', 'typeset', 'export', 'readonly', 'local'),
      repeat(choice(
        $._literal,
        $._simple_variable_name,
        $.variable_assignment,
      )),
    )),

    unset_command: $ => prec.left(seq(
      choice('unset', 'unsetenv'),
      repeat(choice(
        $._literal,
        $._simple_variable_name,
      )),
    )),

    command: $ => prec.left(seq(
      repeat(choice(
        $.variable_assignment,
        field('redirect', $._redirect),
      )),
      field('name', $.command_name),
      choice(
        repeat(choice(
          field('argument', $._literal),
          field('argument', $._extglob_word),
          // a | time -p ls: after a pipe `time` is a command name, so its -p is an argument; the scanner
          // reads -p as the time option wherever the keyword could be (compix patch)
          field('argument', alias($._time_option, $.word)),
          field('argument', alias($._time_end_options, $.word)),
          field('argument', alias($._bare_dollar, '$')),
          field('argument', seq(
            choice('=~', '=='),
            choice($._literal, $.regex),
          )),
          // == or =~ with nothing after it is a plain word: echo ==; ls (compix patch)
          field('argument', alias(choice('=~', '=='), $.word)),
          field('redirect', $.herestring_redirect),
        )),
        $.subshell,
      ),
    )),

    // a | time b: after a pipe bash reads `time` as an ordinary command name (parse.y: it is not a reserved
    // word there), but the grammar has the keyword valid at every statement start (compix patch)
    command_name: $ => choice($._literal, alias('time', $.word)),

    variable_assignment: $ => seq(
      field('name', choice(
        $.variable_name,
        $.subscript,
      )),
      choice(
        '=',
        '+=',
      ),
      field('value', choice(
        $._literal,
        // x=@(a|b), p=+([0-9]).txt: an extended glob as the value (compix patch)
        $._extglob_word,
        $.array,
        $._empty_value,
        alias($._comment_word, $.word),
      )),
    ),

    // a=1 b=2 <newline> foo: the assignments end at the newline; without the dynamic precedence the
    // command reading on over the newline won. It is large so that it also outweighs the -1 of a
    // redirected_statement later in the alternative (compix patch)
    variable_assignments: $ => prec.dynamic(10, seq($.variable_assignment, repeat1($.variable_assignment))),

    subscript: $ => subscriptRule($, $.variable_name, alias($._nested_subscript, $.subscript)),

    // ${things[$foo $bar]}: an associative-array key with blanks between its words (compix patch)
    _subscript_key: $ => seq(subscriptKeyPart($), repeat1(subscriptKeyPart($))),

    // a[b[i]]: a subscript inside a subscript; the inner name is an external token that is only
    // read when a `[` follows it, so that a plain word in an index still lexes as a word (compix patch)
    _nested_subscript: $ => subscriptRule(
      $, alias($._subscript_name, $.variable_name), alias($._nested_subscript, $.subscript),
    ),

    file_redirect: $ => prec.left(seq(
      field('descriptor', optional($.file_descriptor)),
      choice(
        seq(
          choice('<', '>', '>>', '&>', '&>>', '<&', '>&', '>|', '<>'),
          field('destination', repeat1(choice($._literal, $._extglob_word))),
        ),
        seq(
          choice('<&-', '>&-'), // close file descriptor
          optional(field('destination', $._literal)),
        ),
      ),
    )),

    _numbered_file_redirect: $ => prec.left(seq(
      field('descriptor', $.file_descriptor),
      choice(
        seq(
          choice('<', '>', '>>', '&>', '&>>', '<&', '>&', '>|', '<>'),
          field('destination', repeat1(choice($._literal, $._extglob_word))),
        ),
        seq(
          choice('<&-', '>&-'),
          optional(field('destination', $._literal)),
        ),
      ),
    )),

    heredoc_redirect: $ => seq(
      field('descriptor', optional($.file_descriptor)),
      choice('<<', '<<-'),
      $.heredoc_start,
      optional(choice(
        $._heredoc_piped,
        seq(
          field('redirect', repeat1($._redirect)),
          optional(choice(
            $._heredoc_expression,
            // cat <<EOF 2>&1 | tail (compix patch)
            $._heredoc_piped,
            $._heredoc_list,
          )),
        ),
        $._heredoc_expression,
        // cat <<EOF x | wc, cat <<EOF x && y: a pipeline or && || after the arguments too (compix patch)
        seq($._heredoc_command, optional(choice(
          $._heredoc_list,
          $._heredoc_piped,
          $._heredoc_expression,
          // cat <<EOF x >f | wc: redirections after the arguments, then the same tail; a word after
          // a redirection is one more destination, as after a command (compix patch)
          seq(
            field('redirect', repeat1($._redirect)),
            optional(choice(
              $._heredoc_list,
              $._heredoc_piped,
              $._heredoc_expression,
            )),
          ),
        ))),
        $._heredoc_list,
      )),
      /\n/,
      choice($._heredoc_body, $._simple_heredoc_body),
    ),

    _heredoc_pipeline: $ => seq(
      choice('|', '|&'),
      $._statement,
    ),

    // the pipeline node ends before a following ; or &, which belong to the heredoc's line
    _heredoc_piped: $ => seq(
      alias($._heredoc_pipeline, $.pipeline),
      optional($._heredoc_list),
    ),

    _heredoc_expression: $ => seq(
      field('operator', choice('||', '&&')),
      field('right', $._statement),
      optional($._heredoc_list),
    ),

    _heredoc_command: $ => repeat1(field('argument', $._literal)),

    // cat <<EOF; echo done, f <<EOF &: the rest of the heredoc's line after ; or & (compix patch)
    _heredoc_list: $ => seq(
      choice(';', '&'),
      optional(seq(
        $._statement,
        repeat(seq(choice(';', '&'), $._statement)),
        optional(choice(';', '&')),
      )),
    ),

    _heredoc_body: $ => seq(
      $.heredoc_body,
      $.heredoc_end,
    ),

    heredoc_body: $ => seq(
      $._heredoc_body_beginning,
      repeat(choice(
        $.expansion,
        $.simple_expansion,
        $.command_substitution,
        $.heredoc_content,
      )),
    ),

    _simple_heredoc_body: $ => seq(
      alias($.simple_heredoc_body, $.heredoc_body),
      $.heredoc_end,
    ),

    herestring_redirect: $ => prec.left(seq(
      field('descriptor', optional($.file_descriptor)),
      '<<<',
      choice($._literal, $._extglob_word),
    )),

    _numbered_herestring_redirect: $ => prec(-1, seq(
      field('descriptor', $.file_descriptor),
      '<<<',
      choice($._literal, $._extglob_word),
    )),

    _redirect: $ => choice($.file_redirect, $.herestring_redirect),

    // Expressions

    _expression: $ => choice(
      $._literal,
      // A lone - or + is a plain operand in test, as in [ "$x" = - ], and so are
      // -- and ++, as in [ "$1" = -- ] (compix patch; upstream only reads them as operators here).
      prec(-1, alias(tokenLiterals(1, '-', '+'), $.word)),
      prec(-1, alias(tokenLiterals(1, '--', '++'), $.word)),
      // The other operator characters are plain operands too, as in [ -d / ], [ -n % ] and
      // [[ $x == ~ ]] (compix patch). ~ and ! reuse the unary operator's token, so a longer word
      // (~/a) and a negation (! x) are lexed as before and the parser decides by what follows;
      // the others come from the scanner, which reads one only where a lone character is the whole word and
      // an operand ends there ([ -d / ]), so / in $(( a / b )) and a longer word (/a) are untouched.
      prec(-1, alias(tokenLiterals(1, '~'), $.word)),
      prec(-1, alias('!', $.word)),
      prec(-1, alias($._lone_operator, $.word)),
      $.unary_expression,
      $.ternary_expression,
      $.binary_expression,
      $.postfix_expression,
      $.parenthesized_expression,
    ),

    // https://tldp.org/LDP/abs/html/opprecedence.html
    binary_expression: $ => {
      const table = [
        [choice('+=', '-=', '*=', '/=', '%=', '**=', '<<=', '>>=', '&=', '^=', '|='), PREC.UPDATE],
        // = and =~ compare in a test, as == does, so && and || bind looser:
        // [[ $a =~ x || $b =~ y ]] (compix patch; upstream had them at assignment precedence)
        [choice('=', '=~'), PREC.EQUALITY],
        ['||', PREC.LOGICAL_OR],
        ['&&', PREC.LOGICAL_AND],
        ['|', PREC.BITWISE_OR],
        ['^', PREC.BITWISE_XOR],
        ['&', PREC.BITWISE_AND],
        [choice('==', '!=', $._quoted_equality_operator), PREC.EQUALITY],
        [choice('<', '>', '<=', '>=', $._quoted_compare_operator), PREC.COMPARE],
        [$.test_operator, PREC.TEST],
        [choice('<<', '>>'), PREC.SHIFT],
        [choice('+', '-'), PREC.ADD],
        [choice('*', '/', '%'), PREC.MULTIPLY],
        ['**', PREC.EXPONENT],
      ];

      return choice(
        choice(...table.map(([operator, precedence]) => {
          // @ts-ignore
          return prec[operator === '**' ? 'right' : 'left'](precedence, seq(
            field('left', $._expression),
            // @ts-ignore
            field('operator', operator),
            field('right', $._expression),
          ));
        })),
        // = may take a glob (read as a regex token) anywhere in [[ ]], not only as
        // the whole test: [[ $a = lts* && -L $b ]] (compix patch).
        prec(PREC.EQUALITY, seq(
          field('left', $._expression),
          field('operator', choice('=~', '=')),
          field('right', alias($._regex_no_space, $.regex)),
        )),
        prec(PREC.EQUALITY, seq(
          field('left', $._expression),
          field('operator', choice('==', '!=')),
          field('right', $._extglob_blob),
        )),
      );
    },

    // [ "$a" "<" "$b" ], [ "$p" \!= 0 ]: test's operators quoted or escaped, as scripts write
    // them so the shell does not read < > as redirections or ! as history. The blanks around
    // them are part of the token, so a quoted = inside a pattern (*"="*) stays text (compix patch).
    _quoted_equality_operator: _ => token(prec(1, seq(choice(
      '"="', '"=="', '"!="', "'='", "'=='", "'!='", '\\!=', '\\='), /[ \t]/))),
    _quoted_compare_operator: _ => token(prec(1, seq(
      choice('"<"', '">"', "'<'", "'>'", '\\<', '\\>'), /[ \t]/))),

    // ?: groups to the right, as in bash: 1 ? 0 : 1 ? 2 : 3 is 0 (compix patch)
    ternary_expression: $ => prec.right(PREC.TERNARY, seq(
      field('condition', $._expression),
      '?',
      field('consequence', $._expression),
      ':',
      field('alternative', $._expression),
    )),

    unary_expression: $ => choice(
      prec(PREC.PREFIX, seq(
        field('operator', tokenLiterals(1, '++', '--')),
        $._expression,
      )),
      prec(PREC.UNARY, seq(
        field('operator', tokenLiterals(1, '-', '+', '~')),
        $._expression,
      )),
      // [[ ! $t =~ re ]]: ! negates the whole comparison, and binds tighter only than && and ||
      // (compix patch; upstream had it above the comparisons)
      prec.right(PREC.BITWISE_OR, seq(
        field('operator', '!'),
        $._expression,
      )),
      prec.right(PREC.TEST, seq(
        field('operator', $.test_operator),
        $._expression,
      )),
    ),

    postfix_expression: $ => prec(PREC.POSTFIX, seq(
      $._expression,
      field('operator', choice('++', '--')),
    )),

    parenthesized_expression: $ => choice(
      seq(
        '(',
        $._expression,
        ')',
      ),
      // [ \( -f a -o -f b \) ]: the escaped parentheses of test (compix patch).
      seq(
        token(prec(2, '\\(')),
        $._expression,
        token(prec(2, '\\)')),
      ),
    ),

    // Literals

    _literal: $ => choice(
      $.concatenation,
      $._primary_expression,
      alias(prec(-2, repeat1($._special_character)), $.word),
    ),

    _primary_expression: $ => choice(
      $.word,
      alias($._lone_backslash, $.word),
      alias($.test_operator, $.word),
      $.string,
      $.raw_string,
      $.translated_string,
      $.ansi_c_string,
      $.number,
      $.expansion,
      $.simple_expansion,
      $.command_substitution,
      $.process_substitution,
      $.arithmetic_expansion,
      $.brace_expression,
    ),

    // ls *.@(a|b), rm m.!(*.bin|x), "$f"?('.gz'|'.bz2'): an extended glob group in a word
    // (bash with extglob), with one level of groups nested in it. The token takes the plain
    // text around the groups, so it is longer than the word that would stop at the paren.
    // It is an argument, an array element, a for value or a later part of a concatenation,
    // never a command name: at the start of a statement !(cmd) is a negated subshell, as bash
    // reads it without extglob (compix patch).
    _extglob_word: $ => alias($._extglob_group, $.extglob_pattern),

    _extglob_group: _ => {
      const text = /[^\s'"<>{}\[\]()`$|&;\\]/;
      // Inside a group `$` and a backtick start an expansion, so they are not plain text: bash
      // runs $(id) in @(a$(id)|b), so a token that took it would hide the command. An unquoted
      // expansion is left to the structured parse or an ERROR. Quoted parts and escapes are
      // read as bash reads them: a quoted paren does not end the group, `\)` is a literal
      // paren, and `$` or a backtick is plain text inside single quotes or after a backslash
      // (compix patch).
      // `<` and `>` are text only before another plain character: <(cmd) and >(cmd) are process
      // substitutions that bash runs inside a group too (compix patch).
      const inner = choice(
        /[^()\s'"$`\\<>]/,
        /[<>]+[^()\s'"$`\\<>]/,
        /'[^']*'/,
        /"[^"$`\\]*"/,
        /\\[^\n]/,
      );
      const group = seq(
        /[@!+*?]/,
        '(',
        repeat(choice(inner, seq('(', repeat(inner), ')'))),
        ')',
      );
      return token(seq(repeat(text), group, repeat(choice(text, group))));
    },

    arithmetic_expansion: $ => choice(
      seq('$((', optional(commaSep1($._arithmetic_expression)), '))'),
      seq('$[', $._arithmetic_expression, ']'),
    ),

    brace_expression: $ => seq(
      alias($._brace_start, '{'),
      alias(token.immediate(/\d+/), $.number),
      token.immediate('..'),
      alias(token.immediate(/\d+/), $.number),
      token.immediate('}'),
    ),

    _arithmetic_expression: $ => prec(1, choice(
      $._arithmetic_literal,
      alias($._arithmetic_unary_expression, $.unary_expression),
      alias($._arithmetic_ternary_expression, $.ternary_expression),
      alias($._arithmetic_binary_expression, $.binary_expression),
      alias($._arithmetic_postfix_expression, $.postfix_expression),
      alias($._arithmetic_parenthesized_expression, $.parenthesized_expression),
      $.command_substitution,
      // (( $((a + (b/4))) < c )): an arithmetic expansion inside arithmetic (compix patch)
      $.arithmetic_expansion,
    )),

    _arithmetic_hex: $ => seq(/-?0x/, choice($.simple_expansion, $.expansion, $.command_substitution)),

    _arithmetic_literal: $ => prec(1, choice(
      $.number,
      // a hexadecimal constant written with an expansion: $((0x$a)), $((0x${a%:*})) (compix patch)
      alias($._arithmetic_hex, $.number),
      $.subscript,
      $.simple_expansion,
      $.expansion,
      $._simple_variable_name,
      $.variable_name,
      $.string,
      $.raw_string,
    )),

    _arithmetic_binary_expression: $ => {
      const table = [
        [choice('+=', '-=', '*=', '/=', '%=', '**=', '<<=', '>>=', '&=', '^=', '|='), PREC.UPDATE],
        [choice('=', '=~'), PREC.ASSIGN],
        ['||', PREC.LOGICAL_OR],
        ['&&', PREC.LOGICAL_AND],
        ['|', PREC.BITWISE_OR],
        ['^', PREC.BITWISE_XOR],
        ['&', PREC.BITWISE_AND],
        [choice('==', '!='), PREC.EQUALITY],
        [choice('<', '>', '<=', '>='), PREC.COMPARE],
        [choice('<<', '>>'), PREC.SHIFT],
        [choice('+', '-'), PREC.ADD],
        [choice('*', '/', '%'), PREC.MULTIPLY],
        ['**', PREC.EXPONENT],
      ];

      return choice(...table.map(([operator, precedence]) => {
        // @ts-ignore
        return prec.left(precedence, seq(
          field('left', $._arithmetic_expression),
          // @ts-ignore
          field('operator', operator),
          field('right', $._arithmetic_expression),
        ));
      }));
    },

    // ?: groups to the right, as in bash (compix patch)
    _arithmetic_ternary_expression: $ => prec.right(PREC.TERNARY, seq(
      field('condition', $._arithmetic_expression),
      '?',
      field('consequence', $._arithmetic_expression),
      ':',
      field('alternative', $._arithmetic_expression),
    )),

    _arithmetic_unary_expression: $ => choice(
      prec(PREC.PREFIX, seq(
        field('operator', tokenLiterals(1, '++', '--')),
        $._arithmetic_expression,
      )),
      prec(PREC.UNARY, seq(
        field('operator', tokenLiterals(1, '-', '+', '~')),
        $._arithmetic_expression,
      )),
      prec.right(PREC.UNARY, seq(
        field('operator', '!'),
        $._arithmetic_expression,
      )),
    ),

    _arithmetic_postfix_expression: $ => prec(PREC.POSTFIX, seq(
      $._arithmetic_expression,
      field('operator', choice('++', '--')),
    )),

    _arithmetic_parenthesized_expression: $ => seq(
      '(',
      $._arithmetic_expression,
      ')',
    ),


    concatenation: $ => prec(-1, seq(
      choice(
        $._primary_expression,
        alias($._special_character, $.word),
      ),
      repeat1(seq(
        choice($._concat, alias(/`\s*`/, '``')),
        choice(
          $._primary_expression,
          alias($._special_character, $.word),
          alias($._comment_word, $.word),
          alias($._bare_dollar, '$'),
          $._extglob_word,
        ),
      )),
      // A literal $ at the end of a word is the external _bare_dollar above, which looks at the
      // next character; a plain '$' here let `$A/$B/` end at the second $ and read `B/` as a new
      // argument (compix patch).
    )),

    _special_character: _ => token(prec(-1, choice('{', '}', '[', ']'))),

    string: $ => seq(
      '"',
      repeat(seq(
        choice(
          seq(optional('$'), $.string_content),
          $.expansion,
          $.simple_expansion,
          $.command_substitution,
          $.arithmetic_expansion,
        ),
        optional($._concat),
      )),
      optional('$'),
      '"',
    ),

    string_content: _ => token(prec(-1, /([^"`$\\\r\n]|\\(.|\r?\n))+/)),

    translated_string: $ => seq('$', $.string),

    array: $ => seq(
      '(',
      repeat(choice($._literal, $._extglob_word)),
      ')',
    ),

    raw_string: _ => /'[^']*'/,

    ansi_c_string: _ => /\$'([^']|\\')*'/,

    number: $ => choice(
      /-?(0x)?[0-9]+(#[0-9A-Za-z@_]+)?/,
      // the base can be an expansion or command substitution
      seq(/-?(0x)?[0-9]+#/, choice($.simple_expansion, $.expansion, $.command_substitution)),
    ),

    simple_expansion: $ => seq(
      '$',
      choice(
        // Unbraced, a name is an identifier or one digit: $2_n is $2 then
        // _n (compix patch; upstream reads /\w+/, so $2_n as one name).
        alias(choice(/[A-Za-z_]\w*/, /[0-9]/), $.variable_name),
        $._multiline_variable_name,
        $._special_variable_name,
        $.variable_name,
        alias('!', $.special_variable_name),
        alias('#', $.special_variable_name),
      ),
    ),

    string_expansion: $ => seq('$', $.string),

    expansion: $ => seq(
      '${',
      optional($._expansion_body),
      '}',
    ),
    _expansion_body: $ => choice(
      // ${!##} ${!#}
      repeat1(field(
        'operator',
        choice(
          alias($._external_expansion_sym_hash, '#'),
          alias($._external_expansion_sym_bang, '!'),
          alias($._external_expansion_sym_equal, '='),
        ),
      )),
      seq(
        optional(field('operator', token.immediate('!'))),
        choice($.variable_name, $._simple_variable_name, $._special_variable_name, $.subscript),
        choice(
          $._expansion_expression,
          $._expansion_regex,
          $._expansion_regex_replacement,
          $._expansion_regex_removal,
          $._expansion_max_length,
          $._expansion_operator,
        ),
      ),
      seq(
        field('operator', token.immediate('!')),
        choice($._simple_variable_name, $.variable_name),
        optional(field('operator', choice(
          token.immediate('@'),
          token.immediate('*'),
        ))),
      ),
      seq(
        optional(field('operator', immediateLiterals('#', '!', '='))),
        choice(
          $.subscript,
          $._simple_variable_name,
          $._special_variable_name,
          $.command_substitution,
        ),
        repeat(field(
          'operator',
          choice(
            alias($._external_expansion_sym_hash, '#'),
            alias($._external_expansion_sym_bang, '!'),
            alias($._external_expansion_sym_equal, '='),
          ),
        )),
      ),
    ),

    _expansion_expression: $ => prec(1, seq(
      field('operator', immediateLiterals('=', ':=', '-', ':-', '+', ':+', '?', ':?')),
      optional(seq(
        choice(
          alias($._concatenation_in_expansion, $.concatenation),
          $.command_substitution,
          $.word,
          $.expansion,
          $.simple_expansion,
          $.array,
          $.string,
          $.raw_string,
          $.ansi_c_string,
          alias($._expansion_word, $.word),
        ),
      )),
    )),

    _expansion_regex: $ => seq(
      field('operator', choice('#', alias($._immediate_double_hash, '##'), '%', '%%')),
      repeat(choice(
        $.regex,
        alias(')', $.regex),
        $.string,
        $.raw_string,
        alias(/\s+/, $.regex),
      )),
    ),

    _expansion_regex_replacement: $ => seq(
      field('operator', choice('/', '//', '/#', '/%')),
      optional(choice(
        alias($._regex_no_slash, $.regex),
        $.string,
        $.command_substitution,
        seq($.string, alias($._regex_no_slash, $.regex)),
      )),
      // This can be elided
      optional(seq(
        field('operator', '/'),
        optional(seq(
          choice(
            $._primary_expression,
            alias(prec(-2, repeat1($._special_character)), $.word),
            seq($.command_substitution, alias($._expansion_word, $.word)),
            alias($._expansion_word, $.word),
            alias($._concatenation_in_expansion, $.concatenation),
            $.array,
          ),
          field('operator', optional('/')),
        )),
      )),
    ),

    _expansion_regex_removal: $ => seq(
      field('operator', choice(',', ',,', '^', '^^')),
      optional($.regex),
    ),

    _expansion_max_length: $ => seq(
      field('operator', ':'),
      optional(choice(
        $._simple_variable_name,
        $.simple_expansion,
        $.number,
        $.arithmetic_expansion,
        $.expansion,
        $.parenthesized_expression,
        $.command_substitution,
        alias($._expansion_max_length_binary_expression, $.binary_expression),
        // ${x: 1 ? 2 : 3}: the offset and the length are arithmetic expressions (compix patch)
        alias($._expansion_max_length_ternary_expression, $.ternary_expression),
        /\n/,
      )),
      optional(seq(
        field('operator', ':'),
        optional($.simple_expansion),
        optional(choice(
          $._simple_variable_name,
          $.number,
          $.arithmetic_expansion,
          $.expansion,
          $.parenthesized_expression,
          $.command_substitution,
          alias($._expansion_max_length_binary_expression, $.binary_expression),
          alias($._expansion_max_length_ternary_expression, $.ternary_expression),
          /\n/,
        )),
      )),
    ),

    _expansion_max_length_expression: $ => choice(
      $._simple_variable_name,
      $.simple_expansion,
      $.number,
      $.expansion,
      alias($._expansion_max_length_binary_expression, $.binary_expression),
      alias($._expansion_max_length_ternary_expression, $.ternary_expression),
    ),
    // ?: groups to the right, as in bash: 1 ? 0 : 1 ? 2 : 3 is 0 (compix patch)
    _expansion_max_length_ternary_expression: $ => prec.right(PREC.TERNARY, seq(
      field('condition', $._expansion_max_length_expression),
      '?',
      field('consequence', $._expansion_max_length_expression),
      ':',
      field('alternative', $._expansion_max_length_expression),
    )),
    _expansion_max_length_binary_expression: $ => {
      const table = [
        [choice('<', '>', '<=', '>='), PREC.COMPARE],
        [choice('+', '-'), PREC.ADD],
        [choice('*', '/', '%'), PREC.MULTIPLY],
      ];

      return choice(...table.map(([operator, precedence]) => {
        // @ts-ignore
        return prec.left(precedence, seq(
          $._expansion_max_length_expression,
          // @ts-ignore
          field('operator', operator),
          $._expansion_max_length_expression,
        ));
      }));
    },

    _expansion_operator: _ => seq(
      field('operator', token.immediate('@')),
      field('operator', immediateLiterals('U', 'u', 'L', 'Q', 'E', 'P', 'A', 'K', 'a', 'k')),
    ),

    _concatenation_in_expansion: $ => prec(-2, seq(
      choice(
        $.word,
        $.variable_name,
        $.simple_expansion,
        $.expansion,
        $.string,
        $.raw_string,
        $.ansi_c_string,
        $.command_substitution,
        alias($._expansion_word, $.word),
        $.array,
        $.process_substitution,
      ),
      repeat1(seq(
        choice($._expansion_concat, alias(/`\s*`/, '``')),
        choice(
          $.word,
          $.variable_name,
          $.simple_expansion,
          $.expansion,
          $.string,
          $.raw_string,
          $.ansi_c_string,
          $.command_substitution,
          alias($._expansion_word, $.word),
          $.array,
          $.process_substitution,
        ),
      )),
    )),

    command_substitution: $ => choice(
      seq('$(', $._statements, ')'),
      // $((cmd) && cmd): bash reads $(( as arithmetic only when its first group closes right before
      // the final ), otherwise as $( and a subshell; the scanner looks ahead (compix patch)
      seq(alias($._dollar_paren_subshell, '$('), $._statements, ')'),
      seq('$(', field('redirect', $.file_redirect), ')'),
      // `echo a # c` b: the scanner knows it is inside backticks, where a comment ends at the closing
      // backtick, and the body may hold only a comment (compix patch)
      prec(1, seq('`', $._backtick_enter, optional($._statements), alias($._backtick_close, '`'))),
      seq('$`', $._backtick_enter, $._statements, alias($._backtick_close, '`')),
      // bash 5.3: ${ cmd; } and ${| cmd; }, `${` then a blank, newline or | (compix patch)
      seq(
        alias(token(seq('${', /[ \t\n|]/)), '${'),
        optional($._terminated_statement),
        token(prec(-1, '}')),
      ),
    ),

    process_substitution: $ => seq(
      choice('<(', '>('),
      $._statements,
      ')',
    ),

    _extglob_blob: $ => choice(
      $.extglob_pattern,
      seq(
        $.extglob_pattern,
        // any number of quoted parts: *"a"*"b"* (compix patch; upstream takes one)
        repeat1(seq(
          choice($.string, $.raw_string, $.ansi_c_string, $.simple_expansion, $.expansion, $.command_substitution),
          // the part after a quoted part may be plain text: *"$v"_*, *"a"x (compix patch)
          optional(choice($.extglob_pattern, seq($.word, optional($.extglob_pattern)))),
        )),
      ),
    ),

    comment: _ => token(prec(-10, /#.*/)),

    _comment_word: _ => token(prec(-8, seq(
      choice(
        noneOf(...SPECIAL_CHARACTERS),
        seq('\\', noneOf('\\s')),
      ),
      repeat(choice(
        noneOf(...SPECIAL_CHARACTERS),
        seq('\\', noneOf('\\s')),
        '\\ ',
      )),
    ))),

    _simple_variable_name: $ => alias(/\w+/, $.variable_name),
    _multiline_variable_name: $ => alias(
      token(prec(-1, /(\w|\\\r?\n)+/)),
      $.variable_name,
    ),

    _special_variable_name: $ => alias(choice('*', '@', '?', '!', '#', '-', '$', '_'), $.special_variable_name),

    word: _ => token(seq(
      choice(
        noneOf('#', ...SPECIAL_CHARACTERS),
        seq('\\', noneOf('\\s')),
        // echo \ x: a word may start with an escaped blank (compix patch)
        '\\ ',
      ),
      repeat(choice(
        noneOf(...SPECIAL_CHARACTERS),
        seq('\\', noneOf('\\s')),
        '\\ ',
      )),
    )),

    _c_terminator: _ => choice(';', /\n/, '&'),
    _terminator: _ => choice(';', ';;', /\n/, '&'),
  },
});

// One word of a blank-separated subscript key (compix patch)
function subscriptKeyPart($) {
  return choice($.simple_expansion, $.expansion, $.string, $.raw_string, $.command_substitution, $.word);
}

// The subscript `name[index]`, shared by the outer and the nested form (compix patch)
function subscriptRule($, name, nested) {
  return prec.right(seq(
    field('name', name),
    '[',
    field('index', choice($._literal, $.binary_expression, $.unary_expression, $.compound_statement, $.subshell, nested,
      // ${things[$foo $bar]}: an associative-array key with a blank between its words (compix patch)
      alias($._subscript_key, $.concatenation))),
    optional($._concat),
    ']',
    optional($._concat),
  ));
}

/**
 * Returns a regular expression that matches any character except the ones
 * provided.
 *
 * @param  {...string} characters
 *
 * @returns {RegExp}
 */
function noneOf(...characters) {
  const negatedString = characters.map(c => c == '\\' ? '\\\\' : c).join('');
  return new RegExp('[^' + negatedString + ']');
}

/**
 * Creates a rule to optionally match one or more of the rules separated by a comma
 *
 * @param {RuleOrLiteral} rule
 *
 * @returns {ChoiceRule}
 */
function commaSep(rule) {
  return optional(commaSep1(rule));
}

/**
 * Creates a rule to match one or more of the rules separated by a comma
 *
 * @param {RuleOrLiteral} rule
 *
 * @returns {SeqRule}
 */
function commaSep1(rule) {
  return seq(rule, repeat(seq(',', rule)));
}

/**
 *
 * Turns a list of rules into a choice of immediate rule
 *
 * @param {(RegExp | string)[]} literals
 *
 * @returns {ChoiceRule}
 */
function immediateLiterals(...literals) {
  return choice(...literals.map(l => token.immediate(l)));
}

/**
 *
 * Turns a list of rules into a choice of aliased token rules
 *
 * @param {number} precedence
 *
 * @param {(RegExp | string)[]} literals
 *
 * @returns {ChoiceRule}
 */
function tokenLiterals(precedence, ...literals) {
  return choice(...literals.map(l => token(prec(precedence, l))));
}
