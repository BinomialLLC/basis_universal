/**
 * \file simple.cpp
 * Bare minimum example of using the single-file \c basisu_transcoder.cpp.
 * Opens an embedded \c .basis file to test that amalgamating the transcoder
 * worked.
 * \n
 * Uses the committed \c ../basisu_transcoder.cpp (or regenerate via
 * \c create_transcoder.sh / \c combine.py, see ../README.md). The transcoder
 * requires C++17. By default it is built with KTX2 Zstd support, which keeps
 * \c #include "../zstd/zstd.h" and needs the Zstd single-file decoder
 * \c zstd/zstddeclib.c: that file is C, so compile it as C and link the
 * object in. Compile using:
 * \code
 *	cc -c ../../../zstd/zstddeclib.c
 *	c++ -std=c++17 -fno-strict-aliasing -ffp-contract=off -I../../../transcoder simple.cpp zstddeclib.o
 * \endcode
 * Or, without Zstd (Zstd supercompressed KTX2 files, and XUASTC LDR or XUBC7
 * data using Zstd, then cannot be transcoded):
 * \code
 *	c++ -std=c++17 -fno-strict-aliasing -ffp-contract=off -DBASISD_SUPPORT_KTX2_ZSTD=0 simple.cpp
 * \endcode
 * With MSVC (which compiles \c .c files as C):
 * \code
 *	cl /std:c++17 /EHsc /I..\..\..\transcoder simple.cpp ..\..\..\zstd\zstddeclib.c
 * \endcode
 *
 * Example code released under a CC0 license.
 */
#include "../basisu_transcoder.cpp"

using namespace basist;

//********************************* Test Data ********************************/

/**
 * Basis Universal compressed 256x256 RGB texture source (with mipmaps).
 * \n
 * See \c testcard.png for the original. Generate using:
 * \code
 *	basisu -comp_level 5 -linear -global_sel_pal -y_flip -mipmap
 * \endcode
 */
static uint8_t const srcRgb[] = {
#include "testcard.basis.inc"
};

//****************************************************************************/


/**
 * Simple single-file test to test the transcoder can build and run.
 */
int main() {
	basisu_transcoder_init(true);

	basisu_transcoder transcoder;
	if (transcoder.validate_header(srcRgb, sizeof srcRgb)) {
		basisu_file_info fileInfo;
		if (transcoder.get_file_info(srcRgb, sizeof srcRgb, fileInfo)) {
			basisu_image_info info;
			if (transcoder.get_image_info(srcRgb, sizeof srcRgb, info, 0)) {
				printf("Success (file w: %d, h: %d, mips: %d)\n",
					info.m_width, info.m_height, info.m_total_levels);
				return EXIT_SUCCESS;
			}
		}
	}
	return EXIT_FAILURE;
}
