/*
 * EXACT FLOAT ARITHMETIC from here to rscache_fp_exact_end.h: no contraction
 * of a multiply and an add into one fused multiply-add (FMA), whatever the
 * command line says. Included (no guard: it is a region, not a definition)
 * by the decoders whose output must be byte-identical on every target -- the
 * sound effect synthesizer (sound_render.c) and the Vorbis decoder music and
 * recorded samples go through (sound_vorbis.c).
 *
 * Why: WebAssembly has no fused multiply-add, so the browser client computes
 * every a*b+c with two roundings. A native compiler that contracts it (clang
 * does by default, -ffp-contract=on; arm64 and x86 with FMA have the
 * instruction) rounds once, and some effects and every music track then
 * render to different bytes natively than in the browser (effect 8787,
 * songs 0, 1, 2, 50, 100 of osrs242, 2026-12-01). With this region the two
 * agree; taskworker/test/audio_bytes_test.c pins it against hashes made by
 * the wasm build.
 *
 * Scoped by pragma, not by a flag on the unity TU, so the rest of rscache
 * (and every renderer and world builder) keeps the command line's setting.
 * clang: STDC FP_CONTRACT (restored to the command line's at the end). GCC:
 * push_options / optimize (GCC in -std=c11 does not contract anyway, and the
 * x86 lanes' -march have no FMA). MSVC: fp_contract.
 */
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#elif defined(__GNUC__)
#pragma GCC push_options
#pragma GCC optimize("fp-contract=off")
#elif defined(_MSC_VER)
#pragma fp_contract(off)
#endif
