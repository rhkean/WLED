/*
 * Equations on the data bytes of a CAN frame, in the syntax of RaceChrono: https://racechrono.com/support/equations
 *
 * compile() checks the text once and translates it into a list of steps for a small stack machine.
 * isPositive() runs these steps on a frame. Everything except device() and channel() is supported.
 */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <vector>

class CanEquation {
  public:
    static constexpr size_t  MAX_TEXT_LEN  = 128;  // max characters of an equation
    static constexpr uint8_t MAX_NESTING   = 16;   // max brackets, functions and signs inside each other (limits the recursion)
    static constexpr uint8_t STACK_SIZE    = 32;   // max values waiting for an operator
    static constexpr uint8_t MAX_FRAME_LEN = 8;    // classic CAN: at most 8 data bytes

    // a number: 64-bit integer or 64-bit floating point
    struct Value {
      union { int64_t asInt; double asFloat; };
      bool isFloat;
    };

    // translate the text; false if it is not valid (see error() and errorPos())
    bool compile(const char *text);
    // calculate; false if there is no equation, or the frame is too short for a byte the equation uses
    bool evaluate(const uint8_t *data, uint8_t len, Value &result) const;
    // is the result greater than 0? NaN and frames that are too short: false
    bool isPositive(const uint8_t *data, uint8_t len) const;

    const char *error() const { return _error; }       // what is wrong with the text, nullptr if nothing
    size_t errorPos() const { return _errorPos; }      // index of the character where the error was found
    size_t size() const { return _steps.size(); }      // bytes used by the steps

  private:
    std::vector<uint8_t> _steps;   // operation codes, some followed by their constant
    const char *_error = nullptr;
    size_t _errorPos = 0;

    friend class CanEquationParser;
};
