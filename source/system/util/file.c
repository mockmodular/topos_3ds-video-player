//Includes.
#include "system/util/file.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "3ds.h"

#include "system/util/err_types.h"
#include "system/util/log.h"
#include "system/util/str.h"
#include "system/util/util.h"

//Defines.
#define FS_RESULT_ALREADY_EXISTS 0xC82044BEu

//Typedefs.
//N/A.

//Prototypes.
static uint32_t Util_file_make_path(const char* file_name, const char* dir_path, uint16_t** utf16_path, uint16_t** utf16_dir_path);

//Variables.
//N/A.

//Code.
static uint32_t Util_file_ensure_directories(FS_Archive archive, uint16_t* path)
{
	// FSUSER_CreateDirectory only creates the last component. Use the private
	// UTF-16 copy to create each parent before its children, skipping the root.
	for(uint16_t* p = path; ; p++)
	{
		if(*p && *p != '/')
			continue;

		if(p != path && p[-1] != '/')
		{
			uint16_t separator = *p;
			*p = 0;
			uint32_t result = FSUSER_CreateDirectory(archive, fsMakePath(PATH_UTF16, path), FS_ATTRIBUTE_DIRECTORY);
			*p = separator;
			if(result != DEF_SUCCESS && result != FS_RESULT_ALREADY_EXISTS)
				return result;
		}
		if(!*p)
			return DEF_SUCCESS;
	}
}

uint32_t Util_file_save_to_file(const char* file_name, const char* dir_path, const uint8_t* write_data, uint32_t size, bool delete_old_file)
{
	uint16_t* utf16_dir_path = NULL;
	uint16_t* utf16_path = NULL;
	uint32_t written_size = 0;
	uint32_t result = DEF_ERR_OTHER;
	uint64_t offset = 0;
	Handle handle = 0;
	FS_Archive archive = 0;

	if(!file_name || !dir_path || !write_data || size == 0)
		goto invalid_arg;

	result = Util_file_make_path(file_name, dir_path, &utf16_path, &utf16_dir_path);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Util_file_make_path, false, result);
		goto error_other;
	}

	result = FSUSER_OpenArchive(&archive, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""));
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(FSUSER_OpenArchive, false, result);
		goto nintendo_api_failed;
	}

	result = Util_file_ensure_directories(archive, utf16_dir_path);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(FSUSER_CreateDirectory, false, result);
		goto nintendo_api_failed;
	}

	if (delete_old_file)
		FSUSER_DeleteFile(archive, fsMakePath(PATH_UTF16, utf16_path));

	result = FSUSER_CreateFile(archive, fsMakePath(PATH_UTF16, utf16_path), FS_ATTRIBUTE_ARCHIVE, 0);
	if (result != DEF_SUCCESS && result != FS_RESULT_ALREADY_EXISTS)
	{
		DEF_LOG_RESULT(FSUSER_CreateFile, false, result);
		goto nintendo_api_failed;
	}

	result = FSUSER_OpenFile(&handle, archive, fsMakePath(PATH_UTF16, utf16_path), FS_OPEN_WRITE, FS_ATTRIBUTE_ARCHIVE);
	if (result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(FSUSER_OpenFile, false, result);
		goto nintendo_api_failed;
	}

	if (!delete_old_file)
	{
		result = FSFILE_GetSize(handle, &offset);
		if (result != DEF_SUCCESS)
		{
			DEF_LOG_RESULT(FSFILE_GetSize, false, result);
			goto nintendo_api_failed;
		}
	}

	result = FSFILE_Write(handle, &written_size, offset, write_data, size, FS_WRITE_FLUSH);
	if(result == DEF_SUCCESS && written_size != size)
		result = DEF_ERR_OTHER;
	if (result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(FSFILE_Write, false, result);
		goto nintendo_api_failed;
	}

	free(utf16_dir_path);
	free(utf16_path);
	utf16_dir_path = NULL;
	utf16_path = NULL;
	FSFILE_Close(handle);
	FSUSER_CloseArchive(archive);
	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	error_other:
	return result;

	nintendo_api_failed:
	free(utf16_dir_path);
	free(utf16_path);
	utf16_dir_path = NULL;
	utf16_path = NULL;
	if(handle)
		FSFILE_Close(handle);
	if(archive)
		FSUSER_CloseArchive(archive);
	return result;
}

uint32_t Util_file_load_from_file(const char* file_name, const char* dir_path, uint8_t** read_data, uint32_t max_size, uint64_t read_offset, uint32_t* read_size)
{
	uint16_t* utf16_path = NULL;
	uint32_t max_read_size = 0;
	uint32_t result = DEF_ERR_OTHER;
	uint64_t file_size = 0;
	Handle handle = 0;
	FS_Archive archive = 0;

	if(!file_name || !dir_path || !read_data || max_size == 0 || !read_size)
		goto invalid_arg;

	result = Util_file_make_path(file_name, dir_path, &utf16_path, NULL);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Util_file_make_path, false, result);
		goto error_other;
	}

	result = FSUSER_OpenArchive(&archive, ARCHIVE_SDMC, fsMakePath(PATH_EMPTY, ""));
	if (result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(FSUSER_OpenArchive, false, result);
		goto nintendo_api_failed;
	}

	result = FSUSER_OpenFile(&handle, archive, fsMakePath(PATH_UTF16, utf16_path), FS_OPEN_READ, FS_ATTRIBUTE_ARCHIVE);
	if (result != DEF_SUCCESS)
	{
		if(R_MODULE(result) == RM_FS && R_SUMMARY(result) == RS_NOTFOUND)
			result = DEF_ERR_FILE_NOT_FOUND;
		else
		{
			DEF_LOG_RESULT(FSUSER_OpenFile, false, result);
		}
		goto nintendo_api_failed;
	}

	result = FSFILE_GetSize(handle, &file_size);
	if (result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(FSFILE_GetSize, false, result);
		goto nintendo_api_failed;
	}

	if(read_offset < file_size)
		max_read_size = (file_size - read_offset > max_size) ? max_size : (uint32_t)(file_size - read_offset);
	free(*read_data);
	*read_data = (uint8_t*)linearAlloc(max_read_size + 1);
	if(!*read_data)
		goto out_of_memory;

	*read_size = 0;
	if(max_read_size)
		result = FSFILE_Read(handle, read_size, read_offset, *read_data, max_read_size);
	// A short read is not an empty settings file.
	if(result == DEF_SUCCESS && *read_size != max_read_size)
		result = DEF_ERR_OTHER;
	if (result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(FSFILE_Read, false, result);
		goto nintendo_api_failed;
	}

	(*read_data)[*read_size] = 0x00;//Add a null terminator.

	free(utf16_path);
	utf16_path = NULL;
	FSFILE_Close(handle);
	FSUSER_CloseArchive(archive);
	return DEF_SUCCESS;

	invalid_arg:
	return DEF_ERR_INVALID_ARG;

	error_other:
	return result;

	out_of_memory:
	free(utf16_path);
	free(*read_data);
	utf16_path = NULL;
	*read_data = NULL;
	FSFILE_Close(handle);
	FSUSER_CloseArchive(archive);
	return DEF_ERR_OUT_OF_MEMORY;

	nintendo_api_failed:
	free(utf16_path);
	free(*read_data);
	utf16_path = NULL;
	*read_data = NULL;
	if(handle)
		FSFILE_Close(handle);
	if(archive)
		FSUSER_CloseArchive(archive);
	return result;
}

static uint32_t Util_file_make_path(const char* file_name, const char* dir_path, uint16_t** utf16_path, uint16_t** utf16_dir_path)
{
	uint32_t result = DEF_ERR_OTHER;
	ssize_t utf_out_size = 0;
	Str_data path = { 0, };

	result = Util_str_init(&path);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Util_str_init, false, result);
		goto error;
	}

	result = Util_str_format(&path, "%s%s", dir_path, file_name);
	if(result != DEF_SUCCESS)
	{
		DEF_LOG_RESULT(Util_str_format, false, result);
		goto error;
	}

	if(utf16_dir_path)
	{
		uint32_t dir_length = strlen(dir_path);

		*utf16_dir_path = (uint16_t*)malloc((dir_length + 1) * sizeof(uint16_t));
		if(!*utf16_dir_path)
		{
			result = DEF_ERR_OUT_OF_MEMORY;
			goto error;
		}

		utf_out_size = utf8_to_utf16(*utf16_dir_path, (const uint8_t*)dir_path, dir_length);
		(*utf16_dir_path)[(utf_out_size < 0 ? 0 : utf_out_size)] = 0x00;//Add a NULL terminator.
	}
	if(utf16_path)
	{
		*utf16_path = (uint16_t*)malloc((path.length + 1) * sizeof(uint16_t));
		if(!*utf16_path)
		{
			result = DEF_ERR_OUT_OF_MEMORY;
			goto error;
		}

		utf_out_size = utf8_to_utf16(*utf16_path, (uint8_t*)path.buffer, path.length);
		(*utf16_path)[(utf_out_size < 0 ? 0 : utf_out_size)] = 0x00;//Add a NULL terminator.
	}

	Util_str_free(&path);
	return DEF_SUCCESS;

	error:
	Util_str_free(&path);
	if(utf16_path)
	{
		free(*utf16_path);
		*utf16_path = NULL;
	}
	if(utf16_dir_path)
	{
		free(*utf16_dir_path);
		*utf16_dir_path = NULL;
	}
	return result;
}
