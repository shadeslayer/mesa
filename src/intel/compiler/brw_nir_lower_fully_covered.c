/*
 * Copyright (c) 2025 Intel Corporation
 * SPDX-License-Identifier: MIT
 */

#include "compiler/nir/nir_builder.h"
#include "brw_nir.h"

static nir_def *
build_crast(nir_builder *b)
{
   return nir_i2b(b,
                  nir_iand_imm(b, nir_load_fs_msaa_intel(b),
                               INTEL_MSAA_FLAG_CONSERVATIVE_RASTERIZATION));
}

static nir_def *
build_underestimate(nir_builder *b)
{
   return nir_i2b(
      b,
      nir_iand_imm(b, nir_load_fs_msaa_intel(b),
                   INTEL_MSAA_FLAG_CONSERVATIVE_RASTERIZATION_UNDERESTIMATE));
}

static nir_def *
build_fully_covered(nir_builder *b)
{
   /* From the ICL PRM, Wa_220856683:
    *
    *    "Starting in CNL, while designing CPS and depth coverage mode for
    *    input coverage for conservative rasterization implementation changed.
    *    Especially input coverage mode = INNER started ANDing sample mask to
    *    conservative rast mask. This results in the mis-match wrt to the
    *    spec. WA for ICL is to have PS compiler logically OR input coverage
    *    mask to infer if a pixel is fully covered when
    *    INPUT_COVERAGE_MASK_MODE = INNER"
    *
    * To deal with this, we can either OR the coverage mask with the inverse
    * of the sample mask or we can always AND with the sample mask and then
    * compare to the sample mask.  We choose the later as it seems a bit more
    * obvious.
    */

   return nir_ine_imm(b, nir_load_coverage_mask(b), 0);
}

static bool lower_fully_covered(nir_builder *b,
                                nir_intrinsic_instr *intrin)
{
   nir_def *cons_raster = build_crast(b);
   nir_def *under_estimate = build_underestimate(b);

   nir_def_replace(&intrin->def,
                   nir_bcsel(b,
                             under_estimate,
                             nir_imm_true(b),
                             nir_bcsel(b, cons_raster,
                                       build_fully_covered(b),
                                       nir_imm_false(b))));

   return true;
}

static bool
brw_nir_lower_sample_mask_in_instr(nir_builder *b,
                                   nir_intrinsic_instr *intrin,
                                   void *data)
{
   switch (intrin->intrinsic) {
   case nir_intrinsic_load_fully_covered:
      b->cursor = nir_before_instr(&intrin->instr);
      return lower_fully_covered(b, intrin);

   default:
      return false;
   }
}

bool
brw_nir_lower_fully_covered(nir_shader *shader,
                            const struct brw_wm_prog_key *key)
{

   bool progress =
      nir_shader_intrinsics_pass(shader,
                                 brw_nir_lower_sample_mask_in_instr,
                                 nir_metadata_control_flow |
                                 nir_metadata_live_defs |
                                 nir_metadata_divergence,
                                 NULL);
   if (!progress)
        return false;

   if (key->conservative_rast_under != INTEL_NEVER) {
      nir_builder _b = nir_builder_at(
         nir_before_impl(nir_shader_get_entrypoint(shader))),
         *b = &_b;

      nir_terminate_if(
         b,
         nir_iand(b, build_underestimate(b),
                  nir_inot(b, build_fully_covered(b))));

      progress = nir_progress(progress, nir_shader_get_entrypoint(shader),
                              nir_metadata_control_flow);
   }

   return progress;
}
