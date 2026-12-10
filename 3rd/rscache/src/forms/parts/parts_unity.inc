/*
 * Shared parts: readers/writers more than one area's forms call, compiled
 * before every area's forms.
 *
 * OWNED BY THE FRAME (not by any area agent). An area agent that needs a part
 * no other area uses keeps it in its own directory; one that would share a
 * part with another area reports it instead of adding it here. See
 * src/forms/README.md.
 */
