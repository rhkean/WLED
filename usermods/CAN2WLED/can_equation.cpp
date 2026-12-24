#include "can_equation.h"
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#ifdef ARDUINO
#include <strings.h>
#endif

using Value = CanEquation::Value;

// steps of the stack machine; operands are taken from the stack, the result is put back
enum Op : uint8_t {
  OP_CONST_BYTE, OP_CONST_INT, OP_CONST_FLOAT, OP_DATA_BYTE,   // followed by: 1 byte, int64, double, index
  OP_NEG, OP_NOT, OP_INVERT,
  OP_OR, OP_AND, OP_BIT_OR, OP_BIT_XOR, OP_BIT_AND, OP_EQ, OP_NE, OP_LT, OP_GT, OP_LE, OP_GE,
  OP_SHL, OP_SHR, OP_ADD, OP_SUB, OP_MUL, OP_DIV, OP_MOD,
  OP_BITS_UINT, OP_BITS_INT, OP_BITS_UINT_LE, OP_BITS_INT_LE,
  OP_BYTES_UINT, OP_BYTES_INT, OP_BYTES_UINT_LE, OP_BYTES_INT_LE, OP_BYTES_FLOAT, OP_BYTES_FLOAT_LE,
  OP_FLOAT, OP_INT, OP_POW, OP_POW2, OP_SQRT, OP_LOWPASS, OP_HIGHPASS, OP_MIN, OP_MAX, OP_IF, OP_ABS, OP_SCALE, OP_ISNAN
};

struct Function { const char *name; Op op; uint8_t args; bool readsRaw; };   // args: without "raw"
static const Function functions[] = {
  { "bitsToUint",   OP_BITS_UINT,   2, true }, { "bitsToInt",     OP_BITS_INT,     2, true },
  { "bitsToUintLe", OP_BITS_UINT_LE, 2, true }, { "bitsToIntLe",   OP_BITS_INT_LE,  2, true },
  { "bytesToUint",  OP_BYTES_UINT,  2, true }, { "bytesToInt",    OP_BYTES_INT,    2, true },
  { "bytesToUintLe", OP_BYTES_UINT_LE, 2, true }, { "bytesToIntLe", OP_BYTES_INT_LE, 2, true },
  { "bytesToFloat", OP_BYTES_FLOAT, 2, true }, { "bytesToFloatLe", OP_BYTES_FLOAT_LE, 2, true },
  { "float", OP_FLOAT, 1, false }, { "int", OP_INT, 1, false },
  { "pow", OP_POW, 2, false }, { "pow2", OP_POW2, 1, false }, { "sqrt", OP_SQRT, 1, false },
  { "lowPass", OP_LOWPASS, 2, false }, { "highPass", OP_HIGHPASS, 2, false },
  { "min", OP_MIN, 2, false }, { "max", OP_MAX, 2, false },
  { "if", OP_IF, 3, false }, { "abs", OP_ABS, 1, false }, { "scale", OP_SCALE, 5, false }, { "isNaN", OP_ISNAN, 1, false }
};

struct Operator { const char *text; Op op; uint8_t precedence; };   // precedence as in C, higher binds tighter
static const Operator operators[] = {   // two characters first, so that "<=" is not read as "<"
  { "||", OP_OR, 1 }, { "&&", OP_AND, 2 }, { "==", OP_EQ, 6 }, { "!=", OP_NE, 6 }, { "<=", OP_LE, 7 }, { ">=", OP_GE, 7 },
  { "<<", OP_SHL, 8 }, { ">>", OP_SHR, 8 }, { "|", OP_BIT_OR, 3 }, { "^", OP_BIT_XOR, 4 }, { "&", OP_BIT_AND, 5 },
  { "<", OP_LT, 7 }, { ">", OP_GT, 7 }, { "+", OP_ADD, 9 }, { "-", OP_SUB, 9 },
  { "*", OP_MUL, 10 }, { "/", OP_DIV, 10 }, { "%", OP_MOD, 10 }
};

// ---- values ----

static Value makeInt(int64_t number)  { Value value; value.asInt = number; value.isFloat = false; return value; }
static Value makeFloat(double number) { Value value; value.asFloat = number; value.isFloat = true; return value; }
static double toFloat(const Value &value) { return value.isFloat ? value.asFloat : (double)value.asInt; }
static bool   isNan(const Value &value)   { return value.isFloat && isnan(value.asFloat); }
static bool   isSet(const Value &value)   { return value.isFloat ? !isnan(value.asFloat) && value.asFloat != 0 : value.asInt != 0; }

// integer part; false if there is none that fits into 64 bits (NaN, too large)
static bool toInt(const Value &value, int64_t &number) {
  if (!value.isFloat) { number = value.asInt; return true; }
  if (!(value.asFloat >= -9223372036854775808.0 && value.asFloat < 9223372036854775808.0)) return false;
  number = (int64_t)value.asFloat;
  return true;
}

// ---- parser: writes the steps while reading the text once from left to right ----

class CanEquationParser {
  public:
    CanEquationParser(CanEquation &equation, const char *text) : _eq(equation), _start(text), _pos(text) {}

    bool parse() {
      if (!expression(1)) return false;
      skipSpaces();
      return *_pos ? fail("operator expected") : true;
    }

  private:
    CanEquation &_eq;
    const char *_start;
    const char *_pos;
    uint8_t _nesting = 0;
    uint8_t _stackUsed = 0;   // values on the stack after the steps so far

    void skipSpaces() { while (isspace((unsigned char)*_pos)) _pos++; }

    bool fail(const char *message) {
      _eq._error = message;
      _eq._errorPos = _pos - _start;
      return false;
    }

    // add a step that takes "takes" values from the stack and puts one back
    void add(Op op, uint8_t takes) {
      _eq._steps.push_back(op);
      _stackUsed = _stackUsed - takes + 1;
    }

    // add a step that puts a constant on the stack
    bool addConstant(Op op, const void *constant, size_t size) {
      if (_stackUsed >= CanEquation::STACK_SIZE) return fail("too complex");
      add(op, 0);
      const uint8_t *bytes = static_cast<const uint8_t*>(constant);
      _eq._steps.insert(_eq._steps.end(), bytes, bytes + size);
      return true;
    }

    bool expect(char wanted, const char *message) {
      skipSpaces();
      if (*_pos != wanted) return fail(message);
      _pos++;
      return true;
    }

    // operand, followed by operators that bind at least as tightly as minPrecedence
    bool expression(uint8_t minPrecedence) {
      if (!operand()) return false;
      while (true) {
        skipSpaces();
        const Operator *found = nullptr;
        for (const Operator &candidate : operators) {
          if (!strncmp(_pos, candidate.text, strlen(candidate.text))) { found = &candidate; break; }
        }
        if (!found || found->precedence < minPrecedence) return true;
        _pos += strlen(found->text);
        if (!expression(found->precedence + 1)) return false;   // + 1: same precedence is calculated from left to right
        add(found->op, 2);
      }
    }

    // number, byte, function, bracket or sign
    bool operand() {
      skipSpaces();
      if (_nesting >= CanEquation::MAX_NESTING) return fail("too many brackets");
      _nesting++;
      bool ok = operandInside();
      _nesting--;
      return ok;
    }

    bool operandInside() {
      const char first = *_pos;
      if (isdigit((unsigned char)first) || first == '.') return number();
      if (isalpha((unsigned char)first)) return name();
      switch (first) {
        case '(': _pos++; return expression(1) && expect(')', ") expected");
        case '+': _pos++; return operand();
        case '-': _pos++; if (!operand()) return false; add(OP_NEG, 1);    return true;
        case '!': _pos++; if (!operand()) return false; add(OP_NOT, 1);    return true;
        case '~': _pos++; if (!operand()) return false; add(OP_INVERT, 1); return true;
      }
      return fail("number, byte or function expected");
    }

    // hexadecimal (0x...), integer, or floating point (with a dot)
    bool number() {
      const char *end = _pos;
      const bool isHex = _pos[0] == '0' && (_pos[1] == 'x' || _pos[1] == 'X');
      if (isHex) end += 2;
      const char *digits = end;
      unsigned dots = 0;
      uint64_t integer = 0;
      bool tooLarge = false;
      for (; isHex ? isxdigit((unsigned char)*end) : (isdigit((unsigned char)*end) || *end == '.'); end++) {
        if (*end == '.') { dots++; continue; }
        if (dots) continue;
        const uint8_t digit = isdigit((unsigned char)*end) ? *end - '0' : (*end | 0x20) - 'a' + 10;
        const uint64_t limit = isHex ? UINT64_MAX : INT64_MAX;
        if (integer > (limit - digit) / (isHex ? 16 : 10)) tooLarge = true;
        integer = integer * (isHex ? 16 : 10) + digit;
      }
      if (end == digits || dots > 1 || (dots && end == digits + 1) || isalnum((unsigned char)*end) || *end == '_') return fail("invalid number");
      if (dots) {
        const double decimal = strtod(_pos, nullptr);
        _pos = end;
        return addConstant(OP_CONST_FLOAT, &decimal, sizeof(decimal));
      }
      if (tooLarge) return fail("number too large");
      _pos = end;
      const uint8_t small = integer;
      if (small == integer) return addConstant(OP_CONST_BYTE, &small, sizeof(small));
      return addConstant(OP_CONST_INT, &integer, sizeof(integer));
    }

    // read a name; it stays the current position if it is not used
    size_t nameLength() const {
      size_t length = 0;
      while (isalnum((unsigned char)_pos[length]) || _pos[length] == '_') length++;
      return length;
    }
    bool isName(const char *wanted, size_t length) const { return strlen(wanted) == length && !strncasecmp(_pos, wanted, length); }

    // A..H, R2..R9, NaN or a function
    bool name() {
      const size_t length = nameLength();
      const char letter = toupper((unsigned char)*_pos);
      int index = -1;
      if (length == 1) index = letter - 'A';
      else if (length == 2 && letter == 'R' && isdigit((unsigned char)_pos[1])) index = _pos[1] - '2';
      if (index >= 0 && index < CanEquation::MAX_FRAME_LEN) {
        const uint8_t dataIndex = index;
        _pos += length;
        return addConstant(OP_DATA_BYTE, &dataIndex, sizeof(dataIndex));
      }
      if (isName("NaN", length)) {
        const double notANumber = NAN;
        _pos += length;
        return addConstant(OP_CONST_FLOAT, &notANumber, sizeof(notANumber));
      }
      if (isName("raw", length)) return fail("raw is only allowed as first value of bitsTo... and bytesTo...");
      for (const Function &function : functions) if (isName(function.name, length)) {
        _pos += length;
        return arguments(function);
      }
      return fail("unknown name");
    }

    bool arguments(const Function &function) {
      if (!expect('(', "( expected")) return false;
      if (function.readsRaw) {
        skipSpaces();
        const size_t length = nameLength();
        if (!isName("raw", length)) return fail("raw expected");
        _pos += length;
        if (!expect(',', ", expected")) return false;
      }
      for (uint8_t i = 0; i < function.args; i++) {
        if (i && !expect(',', ", expected")) return false;
        if (!expression(1)) return false;
      }
      if (!expect(')', ") expected")) return false;
      add(function.op, function.args);
      return true;
    }
};

bool CanEquation::compile(const char *text) {
  _steps.clear();
  _error = nullptr;
  _errorPos = 0;
  if (strlen(text) > MAX_TEXT_LEN) {
    _error = "too long";
    _errorPos = MAX_TEXT_LEN;
    return false;
  }
  bool ok = CanEquationParser(*this, text).parse();
  if (ok) {   // try it on a full frame, to find places outside of the frame, e.g. bytesToUint(raw, 7, 2)
    const uint8_t zeros[MAX_FRAME_LEN] = {0};
    Value result;
    ok = evaluate(zeros, MAX_FRAME_LEN, result);
    if (!ok) _error = "reads outside of the 8 data bytes";
  }
  if (!ok) _steps.clear();
  _steps.shrink_to_fit();
  return ok;
}

// ---- calculation ----

// read bits (offset and length in bits) from the frame; false if they are not all in the frame
static bool readBits(const uint8_t *data, uint8_t len, int64_t offset, int64_t length, bool littleEndian, uint64_t &bits) {
  if (length < 1 || length > 64 || offset < 0 || offset > 64 || offset + length > len * 8) return false;
  uint64_t frame = 0;
  for (uint8_t i = 0; i < len; i++) frame |= (uint64_t)data[i] << (littleEndian ? 8 * i : 56 - 8 * i);
  if (littleEndian) bits = (frame >> offset) << (64 - length) >> (64 - length);   // offset 0 = lowest bit of the first byte
  else              bits = (frame << offset) >> (64 - length);                    // offset 0 = highest bit of the first byte
  return true;
}

// bitsTo... and bytesTo...; false if the frame is too short
static bool readRaw(Op op, const uint8_t *data, uint8_t len, const Value &offsetValue, const Value &lengthValue, Value &result) {
  int64_t offset, length;
  if (!toInt(offsetValue, offset) || !toInt(lengthValue, length)) return false;
  if (op >= OP_BYTES_UINT) {
    if (offset < 0 || offset > 8 || length < 1 || length > 8) return false;
    offset *= 8;
    length *= 8;
  }
  const bool littleEndian = op == OP_BITS_UINT_LE || op == OP_BITS_INT_LE || op == OP_BYTES_UINT_LE || op == OP_BYTES_INT_LE || op == OP_BYTES_FLOAT_LE;
  const bool isSigned = op == OP_BITS_INT || op == OP_BITS_INT_LE || op == OP_BYTES_INT || op == OP_BYTES_INT_LE;
  uint64_t bits;
  if (!readBits(data, len, offset, length, littleEndian, bits)) return false;
  if (op == OP_BYTES_FLOAT || op == OP_BYTES_FLOAT_LE) {
    if (length == 32) { const uint32_t low = bits; float number; memcpy(&number, &low, sizeof(number)); result = makeFloat(number); return true; }
    if (length == 64) { double number; memcpy(&number, &bits, sizeof(number)); result = makeFloat(number); return true; }
    return false;
  }
  if (isSigned && length < 64 && (bits >> (length - 1))) bits |= UINT64_MAX << length;   // negative: fill up with ones
  result = makeInt((int64_t)bits);
  return true;
}

// operators and functions with two values
static Value calculate(Op op, const Value &a, const Value &b) {
  const bool isFloat = a.isFloat || b.isFloat;   // as in C: integer only if both are integers
  const double x = toFloat(a), y = toFloat(b);
  switch (op) {
    case OP_OR:  return makeInt(isSet(a) || isSet(b));
    case OP_AND: return makeInt(isSet(a) && isSet(b));
    case OP_EQ:  return makeInt(isFloat ? x == y : a.asInt == b.asInt);
    case OP_NE:  return makeInt(isFloat ? x != y : a.asInt != b.asInt);
    case OP_LT:  return makeInt(isFloat ? x <  y : a.asInt <  b.asInt);
    case OP_GT:  return makeInt(isFloat ? x >  y : a.asInt >  b.asInt);
    case OP_LE:  return makeInt(isFloat ? x <= y : a.asInt <= b.asInt);
    case OP_GE:  return makeInt(isFloat ? x >= y : a.asInt >= b.asInt);
    // unsigned: an overflow wraps around instead of being undefined
    case OP_ADD: return isFloat ? makeFloat(x + y) : makeInt((int64_t)((uint64_t)a.asInt + (uint64_t)b.asInt));
    case OP_SUB: return isFloat ? makeFloat(x - y) : makeInt((int64_t)((uint64_t)a.asInt - (uint64_t)b.asInt));
    case OP_MUL: return isFloat ? makeFloat(x * y) : makeInt((int64_t)((uint64_t)a.asInt * (uint64_t)b.asInt));
    case OP_DIV:
    case OP_MOD:
      if (y == 0) return makeFloat(NAN);   // also for floating point: "infinite" would count as true
      if (isFloat) return makeFloat(op == OP_DIV ? x / y : fmod(x, y));
      if (b.asInt == -1) return makeInt(op == OP_DIV ? (int64_t)(0 - (uint64_t)a.asInt) : 0);   // smallest number / -1 would overflow
      return makeInt(op == OP_DIV ? a.asInt / b.asInt : a.asInt % b.asInt);
    case OP_POW:      return makeFloat(pow(x, y));
    case OP_LOWPASS:  return x <= y ? a : makeFloat(NAN);
    case OP_HIGHPASS: return x >= y ? a : makeFloat(NAN);
    case OP_MIN:
    case OP_MAX: {
      if (isNan(a) || isNan(b)) return makeFloat(NAN);
      const bool takeFirst = isFloat ? (op == OP_MIN ? x < y : x > y) : (op == OP_MIN ? a.asInt < b.asInt : a.asInt > b.asInt);
      const Value &taken = takeFirst ? a : b;
      return isFloat ? makeFloat(toFloat(taken)) : taken;
    }
    default: break;
  }
  // bit operations: on the integer parts
  int64_t left, right;
  if (!toInt(a, left) || !toInt(b, right)) return makeFloat(NAN);
  switch (op) {
    case OP_BIT_OR:  return makeInt(left | right);
    case OP_BIT_XOR: return makeInt(left ^ right);
    case OP_BIT_AND: return makeInt(left & right);
    case OP_SHL: return right < 0 || right > 63 ? makeFloat(NAN) : makeInt((int64_t)((uint64_t)left << right));
    case OP_SHR: return right < 0 || right > 63 ? makeFloat(NAN) : makeInt(left >> right);
    default: return makeFloat(NAN);
  }
}

// functions and signs with one value
static Value calculate(Op op, const Value &a) {
  int64_t integer;
  switch (op) {
    case OP_NEG:    return a.isFloat ? makeFloat(-a.asFloat) : makeInt((int64_t)(0 - (uint64_t)a.asInt));
    case OP_NOT:    return makeInt(!isSet(a));
    case OP_INVERT: return toInt(a, integer) ? makeInt(~integer) : makeFloat(NAN);
    case OP_FLOAT:  return makeFloat(toFloat(a));
    case OP_INT:    return toInt(a, integer) ? makeInt(integer) : makeFloat(NAN);
    case OP_POW2:   return calculate(OP_MUL, a, a);
    case OP_SQRT:   return makeFloat(sqrt(toFloat(a)));
    case OP_ABS:    return (a.isFloat ? a.asFloat < 0 : a.asInt < 0) ? calculate(OP_NEG, a) : a;
    case OP_ISNAN:  return makeInt(isNan(a));
    default:        return makeFloat(NAN);
  }
}

bool CanEquation::evaluate(const uint8_t *data, uint8_t len, Value &result) const {
  if (_steps.empty()) return false;
  if (len > MAX_FRAME_LEN) len = MAX_FRAME_LEN;
  Value stack[STACK_SIZE];     // compile() has checked that it is large enough
  Value *top = stack;          // first free place
  const uint8_t *step = _steps.data();
  const uint8_t *end = step + _steps.size();
  while (step < end) {
    const Op op = (Op)*step++;
    switch (op) {
      case OP_CONST_BYTE: *top++ = makeInt(*step++); break;
      case OP_CONST_INT:   { int64_t number; memcpy(&number, step, sizeof(number)); step += sizeof(number); *top++ = makeInt(number); break; }
      case OP_CONST_FLOAT: { double number;  memcpy(&number, step, sizeof(number)); step += sizeof(number); *top++ = makeFloat(number); break; }
      case OP_DATA_BYTE:
        if (*step >= len) return false;
        *top++ = makeInt(data[*step++]);
        break;
      case OP_BITS_UINT: case OP_BITS_INT: case OP_BITS_UINT_LE: case OP_BITS_INT_LE:
      case OP_BYTES_UINT: case OP_BYTES_INT: case OP_BYTES_UINT_LE: case OP_BYTES_INT_LE:
      case OP_BYTES_FLOAT: case OP_BYTES_FLOAT_LE: {
        Value value;
        top -= 2;
        if (!readRaw(op, data, len, top[0], top[1], value)) return false;
        *top++ = value;
        break;
      }
      case OP_NEG: case OP_NOT: case OP_INVERT: case OP_FLOAT: case OP_INT: case OP_POW2: case OP_SQRT: case OP_ABS: case OP_ISNAN:
        top[-1] = calculate(op, top[-1]);
        break;
      case OP_IF:
        top -= 2;
        top[-1] = isSet(top[-1]) ? top[0] : top[1];
        break;
      case OP_SCALE: {   // source, oldA, oldB, newA, newB
        top -= 4;
        const double oldA = toFloat(top[0]), oldB = toFloat(top[1]), newA = toFloat(top[2]), newB = toFloat(top[3]);
        top[-1] = makeFloat(oldA == oldB ? NAN : (toFloat(top[-1]) - oldA) / (oldB - oldA) * (newB - newA) + newA);
        break;
      }
      default:   // two values
        top--;
        top[-1] = calculate(op, top[-1], top[0]);
        break;
    }
  }
  result = stack[0];
  return true;
}

bool CanEquation::isPositive(const uint8_t *data, uint8_t len) const {
  Value result;
  return evaluate(data, len, result) && (result.isFloat ? result.asFloat > 0 : result.asInt > 0);
}
