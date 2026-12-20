/*
 * Velo - C11 cooperative multitasking runtime
 * Copyright (c) 2026 Jukka-Pekka Iivonen <jukkapekkaiivonen@gmail.com>
 * SPDX-License-Identifier: LGPL-2.1-or-later WITH AdditionRef-Velo-Runtime
 *
 * Force-included into every vendored zlib file and included by zlibcore.c
 * before zlib.h: zlib's own Z_PREFIX list (zconf.h) renames each external
 * symbol z_<name>, and this renames that velo_z_<name>, so an app that also
 * links a system libz never has two `deflate`s. z_errmsg is missing from
 * zconf.h's list. The gate `zlib_symbols` holds libvelo_lib.a to it.
 */
#ifndef VELO_ZPREFIX_H
#define VELO_ZPREFIX_H
#define Z_PREFIX
#define z_adler32 velo_z_adler32
#define z_adler32_combine velo_z_adler32_combine
#define z_adler32_combine64 velo_z_adler32_combine64
#define z_adler32_z velo_z_adler32_z
#define z_alloc_func velo_z_alloc_func
#define z_Byte velo_z_Byte
#define z_Bytef velo_z_Bytef
#define z_charf velo_z_charf
#define z_compress velo_z_compress
#define z_compress2 velo_z_compress2
#define z_compress2_z velo_z_compress2_z
#define z_compressBound velo_z_compressBound
#define z_compressBound_z velo_z_compressBound_z
#define z_compress_z velo_z_compress_z
#define z_crc32 velo_z_crc32
#define z_crc32_combine velo_z_crc32_combine
#define z_crc32_combine64 velo_z_crc32_combine64
#define z_crc32_combine_gen velo_z_crc32_combine_gen
#define z_crc32_combine_gen64 velo_z_crc32_combine_gen64
#define z_crc32_combine_op velo_z_crc32_combine_op
#define z_crc32_z velo_z_crc32_z
#define z_deflate velo_z_deflate
#define z_deflateBound velo_z_deflateBound
#define z_deflateBound_z velo_z_deflateBound_z
#define z_deflateCopy velo_z_deflateCopy
#define z_deflate_copyright velo_z_deflate_copyright
#define z_deflateEnd velo_z_deflateEnd
#define z_deflateGetDictionary velo_z_deflateGetDictionary
#define z_deflateInit_ velo_z_deflateInit_
#define z_deflateInit2_ velo_z_deflateInit2_
#define z_deflateParams velo_z_deflateParams
#define z_deflatePending velo_z_deflatePending
#define z_deflatePrime velo_z_deflatePrime
#define z_deflateReset velo_z_deflateReset
#define z_deflateResetKeep velo_z_deflateResetKeep
#define z_deflateSetDictionary velo_z_deflateSetDictionary
#define z_deflateSetHeader velo_z_deflateSetHeader
#define z_deflateTune velo_z_deflateTune
#define z_deflateUsed velo_z_deflateUsed
#define z__dist_code velo_z__dist_code
#define z_error velo_z_error
#define z_free_func velo_z_free_func
#define z_get_crc_table velo_z_get_crc_table
#define z_gzbuffer velo_z_gzbuffer
#define z_gzclearerr velo_z_gzclearerr
#define z_gzclose velo_z_gzclose
#define z_gzclose_r velo_z_gzclose_r
#define z_gzclose_w velo_z_gzclose_w
#define z_gzdirect velo_z_gzdirect
#define z_gzdopen velo_z_gzdopen
#define z_gzeof velo_z_gzeof
#define z_gz_error velo_z_gz_error
#define z_gzerror velo_z_gzerror
#define z_gzFile velo_z_gzFile
#define z_gzflush velo_z_gzflush
#define z_gzfread velo_z_gzfread
#define z_gzfwrite velo_z_gzfwrite
#define z_gzgetc velo_z_gzgetc
#define z_gzgetc_ velo_z_gzgetc_
#define z_gzgets velo_z_gzgets
#define z_gz_header velo_z_gz_header
#define z_gz_headerp velo_z_gz_headerp
#define z_gz_header_s velo_z_gz_header_s
#define z_gz_intmax velo_z_gz_intmax
#define z_gzoffset velo_z_gzoffset
#define z_gzoffset64 velo_z_gzoffset64
#define z_gzopen velo_z_gzopen
#define z_gzopen64 velo_z_gzopen64
#define z_gzopen_w velo_z_gzopen_w
#define z_gzprintf velo_z_gzprintf
#define z_gzputc velo_z_gzputc
#define z_gzputs velo_z_gzputs
#define z_gzread velo_z_gzread
#define z_gzrewind velo_z_gzrewind
#define z_gzseek velo_z_gzseek
#define z_gzseek64 velo_z_gzseek64
#define z_gzsetparams velo_z_gzsetparams
#define z_gz_strwinerror velo_z_gz_strwinerror
#define z_gztell velo_z_gztell
#define z_gztell64 velo_z_gztell64
#define z_gzungetc velo_z_gzungetc
#define z_gzvprintf velo_z_gzvprintf
#define z_gzwrite velo_z_gzwrite
#define z_header velo_z_header
#define z_headerp velo_z_headerp
#define z_header_s velo_z_header_s
#define z_inflate velo_z_inflate
#define z_inflateBack velo_z_inflateBack
#define z_inflateBackEnd velo_z_inflateBackEnd
#define z_inflateBackInit_ velo_z_inflateBackInit_
#define z_inflateCodesUsed velo_z_inflateCodesUsed
#define z_inflateCopy velo_z_inflateCopy
#define z_inflate_copyright velo_z_inflate_copyright
#define z_inflateEnd velo_z_inflateEnd
#define z_inflate_fast velo_z_inflate_fast
#define z_inflate_fixed velo_z_inflate_fixed
#define z_inflateGetDictionary velo_z_inflateGetDictionary
#define z_inflateGetHeader velo_z_inflateGetHeader
#define z_inflateInit_ velo_z_inflateInit_
#define z_inflateInit2_ velo_z_inflateInit2_
#define z_inflateMark velo_z_inflateMark
#define z_inflatePrime velo_z_inflatePrime
#define z_inflateReset velo_z_inflateReset
#define z_inflateReset2 velo_z_inflateReset2
#define z_inflateResetKeep velo_z_inflateResetKeep
#define z_inflateSetDictionary velo_z_inflateSetDictionary
#define z_inflateSync velo_z_inflateSync
#define z_inflateSyncPoint velo_z_inflateSyncPoint
#define z_inflate_table velo_z_inflate_table
#define z_inflateUndermine velo_z_inflateUndermine
#define z_inflateValidate velo_z_inflateValidate
#define z_in_func velo_z_in_func
#define z_internal_state velo_z_internal_state
#define z_intf velo_z_intf
#define z_intmax velo_z_intmax
#define z__length_code velo_z__length_code
#define z_out_func velo_z_out_func
#define z_strwinerror velo_z_strwinerror
#define z__tr_align velo_z__tr_align
#define z__tr_flush_bits velo_z__tr_flush_bits
#define z__tr_flush_block velo_z__tr_flush_block
#define z__tr_init velo_z__tr_init
#define z__tr_stored_block velo_z__tr_stored_block
#define z__tr_tally velo_z__tr_tally
#define z_uInt velo_z_uInt
#define z_uIntf velo_z_uIntf
#define z_uLong velo_z_uLong
#define z_uLongf velo_z_uLongf
#define z_uncompress velo_z_uncompress
#define z_uncompress2 velo_z_uncompress2
#define z_uncompress2_z velo_z_uncompress2_z
#define z_uncompress_z velo_z_uncompress_z
#define z_voidp velo_z_voidp
#define z_voidpc velo_z_voidpc
#define z_voidpf velo_z_voidpf
#define z_zcalloc velo_z_zcalloc
#define z_zcfree velo_z_zcfree
#define z_zError velo_z_zError
#define z_zlibCompileFlags velo_z_zlibCompileFlags
#define z_zlibVersion velo_z_zlibVersion
#define z_errmsg velo_z_errmsg
#endif
