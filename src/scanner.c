#include <stdio.h>
#include "tree_sitter/alloc.h"
#include "tree_sitter/parser.h"
#include <string.h>
#include <wctype.h>

enum TokenType {
  BLOCK_COMMENT_START,
  BLOCK_COMMENT_CONTENT,
  BLOCK_COMMENT_END,

  BLOCK_STRING_START,
  BLOCK_STRING_CONTENT,
  BLOCK_STRING_END,

  XMAKE_BLOCK_NAME,
  XMAKE_BLOCK_END,
};

static inline void consume(TSLexer *lexer) { lexer->advance(lexer, false); }

static inline void skip(TSLexer *lexer) { lexer->advance(lexer, true); }

static inline bool consume_char(char c, TSLexer *lexer) {
  if (lexer->lookahead != c) {
    return false;
  }

  consume(lexer);
  return true;
}

static inline uint8_t consume_and_count_char(char c, TSLexer *lexer) {
  uint8_t count = 0;
  while (lexer->lookahead == c) {
    ++count;
    consume(lexer);
  }
  return count;
}

static inline void skip_whitespaces(TSLexer *lexer) {
  while (iswspace(lexer->lookahead)) {
    skip(lexer);
  }
}

typedef struct {
  char ending_char;
  uint8_t level_count;
} Scanner;

static inline void reset_state(Scanner *scanner) {
  scanner->ending_char = 0;
  scanner->level_count = 0;
}

void *tree_sitter_xmake_external_scanner_create() {
  Scanner *scanner = ts_calloc(1, sizeof(Scanner));
  return scanner;
}

void tree_sitter_xmake_external_scanner_destroy(void *payload) {
  Scanner *scanner = (Scanner *)payload;
  ts_free(scanner);
}

unsigned tree_sitter_xmake_external_scanner_serialize(void *payload, char *buffer) {
  Scanner *scanner = (Scanner *)payload;
  buffer[0] = scanner->ending_char;
  buffer[1] = (char)scanner->level_count;
  return 2;
}

void tree_sitter_xmake_external_scanner_deserialize(void *payload, const char *buffer, unsigned length) {
  Scanner *scanner = (Scanner *)payload;
  if (length == 0) return;
  scanner->ending_char = buffer[0];
  if (length == 1) return;
  scanner->level_count = buffer[1];
}

static bool scan_block_start(Scanner *scanner, TSLexer *lexer) {
  if (consume_char('[', lexer)) {
    uint8_t level = consume_and_count_char('=', lexer);

    if (consume_char('[', lexer)) {
      scanner->level_count = level;
      return true;
    }
  }

  return false;
}

static bool scan_block_end(Scanner *scanner, TSLexer *lexer) {
  if (consume_char(']', lexer)) {
    uint8_t level = consume_and_count_char('=', lexer);

    if (scanner->level_count == level && consume_char(']', lexer)) {
      return true;
    }
  }

  return false;
}

static bool scan_block_content(Scanner *scanner, TSLexer *lexer) {
  while (lexer->lookahead != 0) {
    if (lexer->lookahead == ']') {
      lexer->mark_end(lexer);

      if (scan_block_end(scanner, lexer)) {
        return true;
      }
    } else {
      consume(lexer);
    }
  }

  return false;
}

static bool scan_comment_start(Scanner *scanner, TSLexer *lexer) {
  if (consume_char('-', lexer) && consume_char('-', lexer)) {
    lexer->mark_end(lexer);

    if (scan_block_start(scanner, lexer)) {
      lexer->mark_end(lexer);
      lexer->result_symbol = BLOCK_COMMENT_START;
      return true;
    }
  }

  return false;
}

static bool scan_comment_content(Scanner *scanner, TSLexer *lexer) {
  if (scanner->ending_char == 0) { // block comment
    if (scan_block_content(scanner, lexer)) {
      lexer->result_symbol = BLOCK_COMMENT_CONTENT;
      return true;
    }

    return false;
  }

  while (lexer->lookahead != 0) {
    if (lexer->lookahead == scanner->ending_char) {
      reset_state(scanner);
      lexer->result_symbol = BLOCK_COMMENT_CONTENT;
      return true;
    }

    consume(lexer);
  }

  return false;
}

// xmake: package("x"), target("x"), option("x"), ... are ordinary Lua calls,
// but they open a block that runs to the next opener, their *_end() call, or
// the end of the enclosing block. The scanner recognises both by name so the
// grammar can put the body under a node instead of leaving it as statements.
static const char *const XMAKE_BLOCK_NAMES[] = {
  "package", "target", "option", "rule", "task", "toolchain", "plugin",
  "addon",   "template", "group",
};

static bool is_xmake_block_name(const char *name, size_t len) {
  for (size_t i = 0; i < sizeof(XMAKE_BLOCK_NAMES) / sizeof(XMAKE_BLOCK_NAMES[0]); i++) {
    if (strlen(XMAKE_BLOCK_NAMES[i]) == len && memcmp(XMAKE_BLOCK_NAMES[i], name, len) == 0) {
      return true;
    }
  }

  return false;
}

static bool is_xmake_block_end(const char *name, size_t len) {
  static const char suffix[] = "_end";
  const size_t suffix_len = sizeof(suffix) - 1;

  if (len <= suffix_len || memcmp(name + len - suffix_len, suffix, suffix_len) != 0) {
    return false;
  }

  return is_xmake_block_name(name, len - suffix_len);
}

static bool scan_xmake_block_name(TSLexer *lexer, const bool *valid_symbols) {
  char name[16];
  size_t len = 0;

  while (lexer->lookahead == '_' || iswalpha(lexer->lookahead) || iswdigit(lexer->lookahead)) {
    if (len + 1 >= sizeof(name)) {
      return false;
    }

    name[len++] = (char)lexer->lookahead;
    consume(lexer);
  }

  lexer->mark_end(lexer);

  const bool opener = valid_symbols[XMAKE_BLOCK_NAME] != 0 && is_xmake_block_name(name, len);
  const bool closer = valid_symbols[XMAKE_BLOCK_END] != 0 && is_xmake_block_end(name, len);

  if (!opener && !closer) {
    return false;
  }

  // Both are calls: `package("x")` opens, `target_end()` closes. A
  // `package:add(...)` / `target:add(...)` stays a plain expression.
  while (lexer->lookahead == ' ' || lexer->lookahead == '\t') {
    skip(lexer);
  }

  if (lexer->lookahead != '(') {
    return false;
  }

  lexer->result_symbol = opener ? XMAKE_BLOCK_NAME : XMAKE_BLOCK_END;
  return true;
}

bool tree_sitter_xmake_external_scanner_scan(void *payload, TSLexer *lexer, const bool *valid_symbols) {
  Scanner *scanner = (Scanner *)payload;

  if (valid_symbols[BLOCK_STRING_END] && scan_block_end(scanner, lexer)) {
    reset_state(scanner);
    lexer->result_symbol = BLOCK_STRING_END;
    return true;
  }

  if (valid_symbols[BLOCK_STRING_CONTENT] && scan_block_content(scanner, lexer)) {
    lexer->result_symbol = BLOCK_STRING_CONTENT;
    return true;
  }

  if (valid_symbols[BLOCK_COMMENT_END] && scanner->ending_char == 0 && scan_block_end(scanner, lexer)) {
    reset_state(scanner);
    lexer->result_symbol = BLOCK_COMMENT_END;
    return true;
  }

  if (valid_symbols[BLOCK_COMMENT_CONTENT] && scan_comment_content(scanner, lexer)) {
    return true;
  }

  skip_whitespaces(lexer);

  if ((valid_symbols[XMAKE_BLOCK_NAME] || valid_symbols[XMAKE_BLOCK_END]) &&
      (lexer->lookahead == '_' || iswalpha(lexer->lookahead))) {
    if (scan_xmake_block_name(lexer, valid_symbols)) {
      return true;
    }

    // Not an xmake block opener or closer: let the internal lexer read it.
    return false;
  }

  if (valid_symbols[BLOCK_STRING_START] && scan_block_start(scanner, lexer)) {
    lexer->result_symbol = BLOCK_STRING_START;
    return true;
  }

  if (valid_symbols[BLOCK_COMMENT_START]) {
    if (scan_comment_start(scanner, lexer)) {
      return true;
    }
  }

  return false;
}
