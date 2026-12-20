#if !defined(DEF_ERR_TYPES_H)
#define DEF_ERR_TYPES_H
#include <stdbool.h>
#include <stdint.h>

//Special naming as DEF_ERR_SUCCESS looks confusing.
#define DEF_SUCCESS									(uint32_t)(0x00000000)	//Success.

#define DEF_ERR_FILE_NOT_FOUND                  ((uint32_t)(0xFFFFFFED))
#define DEF_ERR_MVD_OUTPUT_FAILED                ((uint32_t)(0xFFFFFFEE))
#define DEF_ERR_END_OF_FILE                     ((uint32_t)(0xFFFFFFEF))
#define DEF_ERR_OTHER								(uint32_t)(0xFFFFFFFF)	//Something went wrong.
#define DEF_ERR_OUT_OF_MEMORY						(uint32_t)(0xFFFFFFFE)	//Out of memory.
#define DEF_ERR_OUT_OF_LINEAR_MEMORY				(uint32_t)(0xFFFFFFFD)	//Out of memory.
#define DEF_ERR_GAS_RETURNED_NOT_SUCCESS			(uint32_t)(0xFFFFFFFC)	//GAS API returned non-success result.
#define DEF_ERR_STB_IMG_RETURNED_NOT_SUCCESS		(uint32_t)(0xFFFFFFFB)	//Stbi API returned non-success result.
#define DEF_ERR_FFMPEG_RETURNED_NOT_SUCCESS			(uint32_t)(0xFFFFFFFA)	//FFmpeg API returned non-success result.
#define DEF_ERR_INVALID_ARG							(uint32_t)(0xFFFFFFF9)	//Invalid args were provided.
#define DEF_ERR_JSMN_RETURNED_NOT_SUCCESS			(uint32_t)(0xFFFFFFF8)	//JSMN API returned non-success result.
#define DEF_ERR_TRY_AGAIN							(uint32_t)(0xFFFFFFF7)	//Try again later.
#define DEF_ERR_ALREADY_INITIALIZED					(uint32_t)(0xFFFFFFF6)	//Already initialized.
#define DEF_ERR_NOT_INITIALIZED						(uint32_t)(0xFFFFFFF5)	//Not initialized.
#define DEF_ERR_NEED_MORE_INPUT						(uint32_t)(0xFFFFFFF3)	//Need more data to produce an output.
//This is different from DEF_ERR_DECODER_TRY_AGAIN, No video output was made at this call, try again without calling Util_decoder_ready_video_packet().
#define DEF_ERR_DECODER_TRY_AGAIN_NO_OUTPUT			(uint32_t)(0xFFFFFFF2)
//This is different from DEF_ERR_DECODER_TRY_AGAIN_NO_OUTPUT, Video output was made at this call, try again without calling Util_decoder_ready_video_packet().
#define DEF_ERR_DECODER_TRY_AGAIN					(uint32_t)(0xFFFFFFF1)
#define DEF_ERR_MBEDTLS_RETURNED_NOT_SUCCESS		(uint32_t)(0xFFFFFFF0)	//Mbed TLS API returned non-success result.
#define DEF_ERR_DISABLED							(uint32_t)(0xDDDDDDDD)	//This feature has been disabled.
#define DEF_ERR_NO_RESULT_CODE						(uint32_t)(0x12345678)	//No result codes available.

#endif //!defined(DEF_ERR_TYPES_H)
