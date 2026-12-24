// シリアルコマンドの解釈（ハードウェア非依存部分）
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>

enum class Op : uint8_t { Open, Close, Stop, Status, Scan, Pair, Drop, Forget, Diag };

struct Command {
  enum Result : uint8_t { Ok, Unknown, NeedsTarget, BadTarget } result;
  Op op;
  int first;  // 対象のシャッター（0始まり、first〜lastの範囲）
  int last;
};

inline Command parseCommand(const char* line, int count) {
  enum Target : uint8_t {
    None,         // 番号なし
    OptionalAll,  // 省略すると全台（stopはとっさに使うため）
    NumberOrAll,  // 番号か all が必要
    NumberOnly,   // 番号が必要。登録を誤って上書き・削除しないように all は受け付けない
  };
  static const struct {
    const char* name;
    Op op;
    Target target;
  } TABLE[] = {
      {"open", Op::Open, NumberOrAll},     {"close", Op::Close, NumberOrAll},
      {"stop", Op::Stop, OptionalAll},     {"status", Op::Status, OptionalAll},
      {"scan", Op::Scan, None},            {"diag", Op::Diag, None},
      {"pair", Op::Pair, NumberOnly},      {"drop", Op::Drop, NumberOnly},
      {"forget", Op::Forget, NumberOnly},
  };

  char word[12] = "", arg[12] = "", extra[2] = "";
  const int n = sscanf(line, "%11s %11s %1s", word, arg, extra);
  for (const auto& e : TABLE) {
    if (strcmp(word, e.name) != 0) continue;
    Command c{Command::Ok, e.op, 0, 0};
    if (n > 2 || (n == 2 && e.target == None)) c.result = Command::BadTarget;
    if (c.result != Command::Ok || e.target == None) return c;
    if (n < 2) {
      if (e.target == OptionalAll) c.last = count - 1;
      else if (count > 1) c.result = Command::NeedsTarget;
      return c;
    }
    if (strcmp(arg, "all") == 0 && e.target != NumberOnly) {
      c.last = count - 1;
    } else if (strlen(arg) == 1 && arg[0] >= '1' && arg[0] < '1' + count) {
      c.first = c.last = arg[0] - '1';
    } else {
      c.result = Command::BadTarget;
    }
    return c;
  }
  return Command{Command::Unknown, Op::Status, 0, 0};
}
