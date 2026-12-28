/* TJpgDec R0.03 settings for AmbiBack. The library is by ChaN, see the license in tjpgd.c; this copy
   comes from Espressif's component esp_jpeg. Changes for AmbiBack are marked "AmbiBack:". */
#define JD_SZBUF        512   /* stream input buffer */
#define JD_FORMAT       0     /* RGB888 */
#define JD_USE_SCALE    1
#define JD_TBLCLIP      0
#define JD_FASTDECODE   2     /* tables for the Huffman codes */
#define JD_DEFAULT_HUFFMAN 0

#define JD_WORKSIZE     9900  /* work memory for jd_prepare (4:2:0 with JD_FASTDECODE 2 needs 9644) */

/* Other names than the older version in the ROM of the chip */
#define jd_prepare ambi_jd_prepare
#define jd_decomp  ambi_jd_decomp
