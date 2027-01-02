// encode_dto_apply.js
//
// applyEncodeDTO(encoder, dto): applies an encode DTO (built by buildEncodeDTO in
// index.html) to a BasisEncoder instance, in the SAME ORDER as the legacy inline
// encode path; the caller then calls encoder.encode().
//
// PURE: depends only on (encoder, dto) -- no Module, no DOM. That's why it can run
// unchanged on the main thread (non-worker DTO path) AND inside the encode worker
// (which importScripts() this file). All enum values in dto are already ints.
//
// Loaded on the page via <script src> and in the worker via importScripts(), so it
// is the single source of truth for both modes (no duplication / drift).

function applyEncodeDTO(encoder, dto)
{
   // container / threading
   // dto.numWorkerThreads sizes the module instance's global job pool (set by the caller); dto.multithreaded is only true when it's > 0.
   encoder.controlThreading(dto.multithreaded);
   encoder.setCreateKTX2File(dto.createKTX2);
   encoder.setKTX2UASTCSupercompression(dto.ktx2UASTCSupercompression);

   // color / transfer
   encoder.setPerceptual(dto.sRGB);
   if (!dto.isHDRSourceFile)
      encoder.setKTX2AndBasisSRGBTransferFunc(dto.sRGB);
   encoder.setMipSRGB(dto.sRGB);

   // source image (the DTO normalized the 3 legacy cases into one shape:
   // pre-decoded RGBA has real dims; raw file bytes use 0,0 + an img_type)
   const s = dto.source;
   if (s.isHDRTarget)
      encoder.setSliceSourceImageHDR(0, s.bytes, s.width, s.height, s.imgType, s.convertLDRToLinear, s.nitMultiplier);
   else
      encoder.setSliceSourceImage(0, s.bytes, s.width, s.height, s.imgType);

   encoder.setFormatMode(dto.formatMode);
   encoder.setRec2020(dto.rec2020);
   encoder.setDebug(dto.debug);
   encoder.setComputeStats(dto.computeStats);
   encoder.setPrintStats(dto.printStats);
   if (dto.useFastMetrics !== undefined && typeof encoder.setUseFastMetrics === 'function')
      encoder.setUseFastMetrics(!!dto.useFastMetrics);
   encoder.setStatusOutput(dto.statusOutput !== undefined ? !!dto.statusOutput : true);

   // low-level codec opts -- run when the unified checkbox is OFF (legacy).
   // NOTE this can run even for XUBC7 (when checkbox is off); applyUnified then
   // overrides quality/effort afterward, exactly as the legacy path does.
   if (dto.lowLevelOptsEnabled)
   {
      encoder.setUASTCHDRQualityLevel(dto.uastcHDRQuality);
      encoder.setASTC_HDR_6x6_Level(dto.astcHDR6x6Level);
      encoder.setLambda(dto.astc6x6Lambda);

      // three-way quality branch (mirrors legacy): XUBC7 defers to the unified
      // call (no setQualityLevel here); XUASTC uses DCT; everything else ETC1S.
      if (dto.isXUBC7Target)
      {
         // intentionally nothing -- applyUnified handles XUBC7 quality/effort
      }
      else if (dto.isXUASTCLDRTarget)
      {
         if (dto.xuastcDCTQuality < 100)
         {
            encoder.setQualityLevel(dto.xuastcDCTQuality);
            encoder.setXUASTCLDRUseDCT(true);
         }
      }
      else
      {
         encoder.setQualityLevel(dto.etc1sQuality);
      }

      encoder.setASTCOrXUASTCLDREffortLevel(dto.astcXuastcEffortLevel);
      encoder.setRDOUASTC(dto.rdoUASTC);
      encoder.setRDOUASTCQualityScalar(dto.rdoUASTCQualityScalar);
      encoder.setPackUASTCFlags(dto.packUASTCFlags);
      encoder.setETC1SCompressionLevel(dto.etc1sCompLevel);
   }

   // always-applied opts (available even when the unified path is used)
   encoder.setXUASTCLDRForceDisableRGBDualPlane(dto.xuastcDisableRGBDualPlane);
   encoder.setXUASTCLDRForceDisableSubsets(dto.xuastcDisableSubsets);
   encoder.setXUASTCLDRUseBlurring(dto.xuastcUseBlur);
   encoder.setXUASTCLDRSelectCompressor(dto.xuastcSelectCompressor);
   if (typeof encoder.setXUASTCLDRASTCGWatchdog === 'function')
      encoder.setXUASTCLDRASTCGWatchdog(dto.xuastcASTCGWatchdog !== false);
   encoder.setXUASTCLDRHeavySubsetUsage(dto.xuastcHeavySubsetUsage);
   encoder.setXUASTCLDRMaxStripes(dto.xuastcMaxStripes);
   encoder.setXUASTCLDRForceStripes(dto.xuastcForceStripes);
   encoder.setXUASTCLDRSelfValidate(dto.xuastcSelfValidate);
   encoder.setXUASTCLDRModelPriming(dto.xuastcModelPriming);
   if (dto.xuastc25Compatible && (typeof encoder.setXUASTCLDR25Compatible === 'function'))
      encoder.setXUASTCLDR25Compatible(true);
   encoder.setXUASTCLDRSharpenMode(dto.xuastcSharpenMode);
   encoder.setXUASTCLDRSharpenAmount(dto.xuastcSharpenAmount);
   if (typeof encoder.setXUASTCLDRSharpenSigma === 'function')
      encoder.setXUASTCLDRSharpenSigma(Number.isFinite(dto.xuastcSharpenSigma) ? dto.xuastcSharpenSigma : 1.5);
   encoder.setXUASTCLDRDeblockingMode(dto.xuastcDeblockingMode);
   encoder.setXUASTCLDRNumDeblockingPasses(dto.xuastcNumDeblockingPasses);
   encoder.setASTCOrXUASTCLDRWeights(dto.weights[0], dto.weights[1], dto.weights[2], dto.weights[3]);
   encoder.setSwizzle(dto.swizzle[0], dto.swizzle[1], dto.swizzle[2], dto.swizzle[3]);
   encoder.setXUASTCLDRSyntax(dto.xuastcSyntax);
   // the unified LRDO level (the formats Module.isLRDOSupported() reports; 0 if the format doesn't use it; encoder builds without the setter lack it)
   if (typeof encoder.setLRDOLevel === 'function')
      encoder.setLRDOLevel(dto.lrdoLevel);
   if (dto.xuastcRDOSupported)
      applyXUASTCRDOTuning(encoder, dto.xuastcRdoTuning);
   encoder.setXUBC7NumStripes(dto.xubc7NumStripes);
   encoder.setXUBC7Encoder(dto.xubc7Encoder);
   encoder.setXUBC7BC7EScalarLevel(dto.xubc7BC7EScalarLevel);
   // XUBC7 exact opaque alpha (bc7f and bc7e_scalar); encoder builds without the setter lack it (warn if it was asked for)
   if (typeof encoder.setXUBC7ExactOpaqueAlpha === 'function')
      encoder.setXUBC7ExactOpaqueAlpha(!!dto.xubc7ExactOpaqueAlpha);
   else if (dto.xubc7ExactOpaqueAlpha)
      console.warn('XUBC7 exact opaque alpha requested, but this encoder module has no setXUBC7ExactOpaqueAlpha(): not applied');

   // mipmaps
   encoder.setMipGen(dto.mipGen);
   encoder.setMipFilter(dto.mipFilter);
   encoder.setMipScale(dto.mipScale);
   encoder.setMipSmallestDimension(dto.mipSmallestDim);
   encoder.setMipRenormalize(dto.mipRenormalize);
   encoder.setMipWrapping(dto.mipWrapping);
   if (typeof encoder.setMipFast === 'function')
      encoder.setMipFast(dto.mipFast !== false);
   else if (dto.mipFast === false)
      console.warn('Slow mipmap generation (from level 0) requested, but this encoder module has no setMipFast(): not applied (rebuild the WASM, hard-reload)');
   encoder.setYFlip(dto.yFlip);
   // make each image's width/height divisible by 4 (D3D BC): 0 off, 1 replicate, 2 resize, 3 point (set on every encode: no stale mode in a reused encoder)
   applyEnsureDivisibleBy4Mode(encoder, dto.ensureDivisibleBy4Mode);

   // unified quality/effort LAST -- it intentionally overrides some of the
   // codec-specific low-level options set above (matches the legacy path)
   if (dto.applyUnified)
      encoder.setFormatModeAndQualityEffort(dto.formatMode, dto.unifiedQuality, dto.unifiedEffort, true);
}

// applyEnsureDivisibleBy4Mode(encoder, mode): the "Ensure dimensions divisible by 4" pulldown's mode, through
// encoder.setEnsureDivisibleBy4Mode(): 0 = off, 1 = replicate (duplicate the right/bottom edge pixels), 2 = resize (tent filter,
// edges per setMipWrapping(), the "Mip Wrapping" checkbox: clamped unless it is checked), 3 = point (nearest-neighbor point sampling,
// no filtering). The plain ints equal Module.ensure_div4_mode.cNone/cReplicate/cResize/cPointResample.value, so this stays Module-free.
// Called on EVERY encode (off included), so a reused encoder (the persistent worker's) never keeps an earlier encode's mode.
// A value outside 0-3 warns and uses 0. An encoder build without the setter: warns when a mode other than off was asked for.
// PURE (encoder + mode only): used by applyEncodeDTO() and by the page's inline (non-DTO) encode path.
function applyEnsureDivisibleBy4Mode(encoder, mode)
{
   let m = mode | 0;
   if ((m < 0) || (m > 3) || (m !== Number(mode)))
   {
      console.warn('Ensure dimensions divisible by 4: invalid mode ' + mode + ', using 0 (off)');
      m = 0;
   }

   if (typeof encoder.setEnsureDivisibleBy4Mode === 'function')
   {
      if (!encoder.setEnsureDivisibleBy4Mode(m))
         console.warn('Ensure dimensions divisible by 4: the encoder rejected mode ' + m + ': not applied');
   }
   else if (m !== 0)
      console.warn('Ensure dimensions divisible by 4 (mode ' + m + ') requested, but this encoder module has no setEnsureDivisibleBy4Mode(): not applied (rebuild the WASM, hard-reload)');
}

// applyXUASTCRDOTuning(encoder, overrides): resets the encoder's XUASTC LDR RDO low-level tuning to the defaults, then applies
// overrides ({ name: value }: KTX2 Studio's console tuning, window.xuastcRdoTuning on the page) through encoder.setXUASTCLDRRDOTuning()
// (which rejects, and prints, unknown names). Logs the applied values to the console when there are any.
// PURE (encoder + overrides only): used by applyEncodeDTO() and by the page's inline (non-DTO) encode path.
function applyXUASTCRDOTuning(encoder, overrides)
{
   if (typeof encoder.resetXUASTCLDRRDOTuning !== 'function')
      return;

   encoder.resetXUASTCLDRRDOTuning();
   if (!overrides)
      return;

   const applied = {};
   let numApplied = 0;
   for (const name of Object.keys(overrides))
   {
      if (encoder.setXUASTCLDRRDOTuning(name, Number(overrides[name])))
      {
         applied[name] = encoder.getXUASTCLDRRDOTuning(name);
         numApplied++;
      }
   }

   if (numApplied)
      console.log('XUASTC LDR RDO tuning overrides applied to this encode: ' + JSON.stringify(applied));
}

// applyDDSEncodeDTO(encoder, dto): applies ONLY the DDS-export-specific options on top of a
// BasisEncoder that has ALREADY had applyEncodeDTO() run on it. The caller then calls
// encoder.encodeToDDS(buffer). Used by the DDS-export path (worker 'encodeDDS' message).
//
// PURE: depends only on (encoder, dto) -- no Module, no DOM (same contract as applyEncodeDTO).
//
// Everything DDS shares with KTX2 (source image, sRGB transfer func, perceptual, channel weights,
// mips, etc.) was already set by applyEncodeDTO() and is consumed by encodeToDDS()/build_dds()
// unchanged -- so we only set the genuinely NEW things here: the output format + BC7 packer knobs.
function applyDDSEncodeDTO(encoder, dto)
{
   encoder.setDDSFormatEnum(dto.ddsFormat);
   encoder.setDDSBC7Encoder(dto.ddsBC7Encoder);
   encoder.setDDSBC7FLevel(dto.ddsBC7FLevel);
   encoder.setDDSBC7EScalarLevel(dto.ddsBC7EScalarLevel);
   // BC7 exact opaque alpha (bc7f and bc7e_scalar); encoder builds without the setter lack it (warn if it was asked for)
   if (typeof encoder.setDDSBC7ExactOpaqueAlpha === 'function')
      encoder.setDDSBC7ExactOpaqueAlpha(!!dto.ddsBC7ExactOpaqueAlpha);
   else if (dto.ddsBC7ExactOpaqueAlpha)
      console.warn('BC7 .DDS exact opaque alpha requested, but this encoder module has no setDDSBC7ExactOpaqueAlpha(): not applied');
}
