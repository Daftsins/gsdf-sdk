// parseCommentedJson: JSON plus // and /* */ comments, the line of every value, and an error that
// names its line. Ported from the text-mode patch checks of the engine this reader came from (the reader lives here now).
#include <gsdf/json.h>

#include <cstdio>
#include <string>

static int g_fail = 0;
#define CHECK(cond, ...)                                  \
  do {                                                    \
    if (!(cond)) {                                        \
      ++g_fail;                                           \
      std::printf("  check failed: ");                    \
      std::printf(__VA_ARGS__);                           \
      std::printf("\n");                                  \
    }                                                     \
  } while (0)

// A refused text must report this line, in "line N: ..." form, with this word in the message.
static void broken(const char* name, const std::string& text, int line, const char* word) {
  const gsdf::CommentedJson r = gsdf::parseCommentedJson(text);
  CHECK(!r.ok, "%s was accepted", name);
  CHECK(r.errorLine == line, "%s: expected line %d, got %d (%s)", name, line, r.errorLine, r.error.c_str());
  CHECK(r.error.rfind("line " + std::to_string(line) + ": ", 0) == 0, "%s: message form: %s", name,
        r.error.c_str());
  CHECK(r.error.find(word) != std::string::npos, "%s: message lacks \"%s\": %s", name, word, r.error.c_str());
}

int main() {
  using gsdf::parseCommentedJson;
  using gsdf::CommentedJson;

  // Comments anywhere whitespace may be; text containing // or /* is not a comment.
  CommentedJson t = parseCommentedJson(
      "{ /* a\n b */ \"k\" /* x */ : // end\n [1, /*c*/ 2], \"u\": \"http://x /* y */ \\u00e9\\ud83d\\ude00\" }");
  CHECK(t.ok, "comments: %s", t.error.c_str());
  CHECK(t.errorLine == 0 && t.error.empty(), "no error when ok");
  CHECK(t.root["k"].size() == 2 && t.root["k"].at(1).asNumber() == 2, "array after comments");
  CHECK(t.root["u"].asString() == "http://x /* y */ \xc3\xa9\xf0\x9f\x98\x80", "string with // and escapes");
  CHECK(t.lineOf["/k"] == 3, "line after a block comment and a line comment: %d", t.lineOf["/k"]);

  // Numbers match the SDK's parser.
  t = parseCommentedJson("[-1.5e2, 0.25, 7]");
  CHECK(t.ok && t.root.at(0).asNumber() == -150.0 && t.root.at(1).asNumber() == 0.25, "numbers");

  // Windows line ends count one line each.
  t = parseCommentedJson("{\r\n\"a\": 1,\r\n\"b\": 2\r\n}");
  CHECK(t.ok && t.lineOf["/b"] == 3, "CRLF lines");

  // Keys with / and ~ get escaped pointers.
  t = parseCommentedJson("{\"a/b\": 1, \"c~d\": 2}");
  CHECK(t.ok && t.lineOf.count("/a~1b") && t.lineOf.count("/c~0d"), "pointer escapes");

  // The line of a value inside a nested array.
  t = parseCommentedJson("{\n\"a\": [\n  1,\n  {\n    \"b\": 5\n  }\n]\n}");
  CHECK(t.ok, "nested: %s", t.error.c_str());
  CHECK(t.lineOf["/a"] == 2 && t.lineOf["/a/0"] == 3 && t.lineOf["/a/1"] == 4, "array item lines");
  CHECK(t.lineOf["/a/1/b"] == 5, "line of /a/1/b: %d", t.lineOf["/a/1/b"]);
  CHECK(t.lineOf[""] == 1, "root line");

  // Not JSON at all.
  CHECK(!parseCommentedJson("").ok, "empty text refused");
  CHECK(!parseCommentedJson("{\"a\": }").ok, "missing value refused");

  // Nesting right at the limit is fine, two over is refused.
  const int kMax = gsdf::JsonValue::kMaxDepth;
  CHECK(parseCommentedJson(std::string(kMax, '[') + std::string(kMax, ']')).ok, "depth %d allowed", kMax);
  CHECK(!parseCommentedJson(std::string(kMax + 2, '[') + std::string(kMax + 2, ']')).ok,
        "depth over the limit refused");

  // Strict JSON stays strict: JsonValue::parse still refuses comments.
  {
    std::string e;
    gsdf::JsonValue::parse("[1, /* c */ 2]", &e);
    CHECK(!e.empty(), "strict parse still refuses comments");
  }

  // The broken cases of the earlier engine's bad_text_*.gsdf fixtures, each with its expected line and word.
  const std::string head = "{\n  \"format\": 1,\n  \"name\": \"T\",\n";
  const std::string tail = "  \"modules\": {\n    \"a\": { \"type\": \"gain/v1\" }\n  }\n}\n";
  broken("bad_escape", "{\n  \"format\": 1,\n  \"name\": \"T\\q\",\n" + tail, 3, "escape");
  broken("duplicate_key", head + "  \"name\": \"U\",\n" + tail, 4, "duplicate key");
  broken("missing_comma", "{\n  \"format\": 1\n    \"name\": \"T\",\n" + tail, 3, "expected");
  broken("no_value", "{\n  \"format\": ,\n  \"name\": \"T\",\n" + tail, 2, "expected a value");
  broken("nonfinite", head + "  \"big\": 1e999,\n" + tail, 4, "not a number");
  broken("text_after_end", head + tail + "junk\n", 8, "more text");
  broken("too_deep", head + "  \"notes\": " + std::string(kMax + 2, '[') + std::string(kMax + 2, ']') + ",\n" + tail,
         4, "nested");
  broken("trailing_comma_array", "{\n  \"w\": [\n    [1, 2],\n  ]\n}\n", 4, "comma");
  broken("trailing_comma_object", "{\n  \"modules\": {\n    \"a\": 1,\n  }\n}\n", 4, "comma");
  broken("unterminated_comment", "/* this comment has no end\n" + head + tail, 1, "never closed");
  broken("unterminated_string", "{\n  \"format\": 1,\n  \"name\": \"T,\n" + tail, 3, "never closed");

  if (g_fail) std::printf("commented_json_test: %d failed\n", g_fail);
  return g_fail ? 1 : 0;
}
