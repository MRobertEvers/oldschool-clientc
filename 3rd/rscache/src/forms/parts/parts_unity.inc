/*
 * Shared parts: readers/writers more than one area's forms call, compiled
 * before every area's forms.
 *
 * OWNED BY THE FRAME (not by any area agent). An area agent that needs a part
 * no other area uses keeps it in its own directory; one that would share a
 * part with another area reports it instead of adding it here. See
 * src/forms/README.md.
 */

// clang-format off
/* The opcode-stream driver every opcode-stream form is a table for. See
 * src/forms/parts/README.md. */
#include "opstream.c"
// clang-format on
