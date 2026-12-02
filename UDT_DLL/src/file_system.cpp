#include "file_system.hpp"
#include "utils.hpp"
#include "scoped_stack_allocator.hpp"
#include "path.hpp"
#include "thread_local_allocators.hpp"


#if defined(_WIN32)


#include <Windows.h>
#include <Shlwapi.h>


bool IsValidDirectory(const char* folderPath)
{
	udtVMLinearAllocator& allocator = udtThreadLocalAllocators::GetTempAllocator();
	udtVMScopedStackAllocator allocatorScope(allocator);

	wchar_t* const wideFolderPath = udtString::ConvertToUTF16(allocator, udtString::NewConstRef(folderPath));
	const DWORD attribs = GetFileAttributesW(wideFolderPath);

	return attribs != INVALID_FILE_ATTRIBUTES && (attribs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

bool IsValidFile(const char* filePath)
{
	udtVMLinearAllocator& allocator = udtThreadLocalAllocators::GetTempAllocator();
	udtVMScopedStackAllocator allocatorScope(allocator);

	wchar_t* const wideFilePath = udtString::ConvertToUTF16(allocator, udtString::NewConstRef(filePath));
	const DWORD attribs = GetFileAttributesW(wideFilePath);

	return attribs != INVALID_FILE_ATTRIBUTES && (attribs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool GetDirectoryFileList(udtFileListQuery& query)
{
	udtVMArray<udtString> folders("FileListQuery::FoldersArray");
	folders.Add(query.FolderPath);

	int errorCount = 0;
	while(!folders.IsEmpty())
	{
		const udtString folderPath = folders[folders.GetSize() - 1];
		folders.Remove(folders.GetSize() - 1);

		udtString queryPath;
		if(!udtPath::Combine(queryPath, query.TempAllocator, folderPath, "*"))
		{
			errorCount++;
			continue;
		}

		wchar_t* const wideQueryPath = udtString::ConvertToUTF16(query.TempAllocator, queryPath);
		WIN32_FIND_DATAW findData;
		const HANDLE findHandle = FindFirstFileW(wideQueryPath, &findData);
		if(findHandle == INVALID_HANDLE_VALUE)
		{
			errorCount++;
			continue;
		}

		do
		{
			udtString fileName = udtString::NewFromUTF16(query.TempAllocator, findData.cFileName);
			if(udtString::StartsWith(fileName, "."))
			{
				continue;
			}

			if((findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0)
			{
				if(query.Recursive)
				{
					udtString subFolderPath;
					if(!udtPath::Combine(subFolderPath, query.TempAllocator, folderPath, fileName))
					{
						errorCount++;
						continue;
					}
					folders.Add(subFolderPath);
				}
				continue;
			}

			const u64 fileSize = (u64)findData.nFileSizeLow + ((u64)findData.nFileSizeHigh << 32);
			if(query.FileFilter != NULL && !(*query.FileFilter)(fileName.GetPtr(), fileSize, query.UserData))
			{
				continue;
			}

			udtString filePath;
			if(!udtPath::Combine(filePath, query.TempAllocator, folderPath, fileName))
			{
				errorCount++;
				continue;
			}

			udtFileInfo info;
			info.Name = udtString::NewCloneFromRef(query.PersistAllocator, fileName);
			info.Path = udtString::NewCloneFromRef(query.PersistAllocator, filePath);
			info.Size = fileSize;
			query.Files.Add(info);
		}
		while(FindNextFileW(findHandle, &findData) != 0);

		FindClose(findHandle);
	}

	return errorCount == 0;
}

static u64 GetFileSize(udtVMLinearAllocator& allocator, const char* filePath)
{
	wchar_t* const widePath = udtString::ConvertToUTF16(allocator, udtString::NewConstRef(filePath));
	const HANDLE file = CreateFileW(widePath, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if(file == INVALID_HANDLE_VALUE)
	{
		return 0;
	}

	LARGE_INTEGER fileSize;
	if(GetFileSizeEx(file, &fileSize) == 0)
	{
		return 0;
	}

	return (u64)fileSize.QuadPart;
}

static udtString GetFileName(udtVMLinearAllocator& alloc, udtVMLinearAllocator& tempAlloc, const char* filePath)
{
	wchar_t* const widePath = udtString::ConvertToUTF16(tempAlloc, udtString::NewConstRef(filePath));
	wchar_t* const wideName = PathFindFileNameW(widePath);
	const udtString name = udtString::NewFromUTF16(alloc, wideName);

	return name;
}

void AddSingleFile(udtFileListQuery& query, const char* filePath)
{
	udtFileInfo file;
	file.Name = GetFileName(query.PersistAllocator, query.TempAllocator, filePath);
	file.Path = udtString::NewClone(query.PersistAllocator, filePath);
	file.Size = GetFileSize(query.TempAllocator, filePath);
	query.Files.Add(file);
}


#else


#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <dirent.h>


bool IsValidDirectory(const char* folderPath)
{
	if(folderPath == NULL)
	{
		return false;
	}

	struct stat status = {};
	if(stat(folderPath, &status) != 0)
	{
		return false;
	}

	return (bool)S_ISDIR(status.st_mode);
}

bool IsValidFile(const char* filePath)
{
	if(filePath == NULL)
	{
		return false;
	}

	struct stat status = {};
	if(stat(filePath, &status) != 0)
	{
		return false;
	}

	return (bool)S_ISREG(status.st_mode);
}

bool GetDirectoryFileList(udtFileListQuery& query)
{
	udtVMArray<udtString> folders("FileListQuery::FoldersArray");
	folders.Add(query.FolderPath);

	int errorCount = 0;
	while(!folders.IsEmpty())
	{
		const udtString folderPath = folders[folders.GetSize() - 1];
		folders.Remove(folders.GetSize() - 1);

		DIR* const dirHandle = opendir(folderPath.GetPtr());
		if(dirHandle == NULL)
		{
			errorCount++;
			continue;
		}

		struct dirent* dirEntry;
		while((dirEntry = readdir(dirHandle)) != NULL)
		{
			if(udtString::StartsWith(udtString::NewConstRef(dirEntry->d_name), "."))
			{
				continue;
			}

			if((dirEntry->d_type & DT_DIR) != 0)
			{
				if(query.Recursive)
				{
					udtString subFolderPath;
					if(!udtPath::Combine(subFolderPath, query.TempAllocator, folderPath, dirEntry->d_name))
					{
						errorCount++;
						continue;
					}
					folders.Add(subFolderPath);
				}
				continue;
			}

			if((dirEntry->d_type & DT_REG) == 0)
			{
				// Not a regular file.
				continue;
			}

			udtString filePath;
			if(!udtPath::Combine(filePath, query.TempAllocator, folderPath, dirEntry->d_name))
			{
				errorCount++;
				continue;
			}

			const u64 fileSize = udtFileStream::GetFileLength(filePath.GetPtr());
			if(query.FileFilter != NULL && !(*query.FileFilter)(dirEntry->d_name, fileSize, query.UserData))
			{
				continue;
			}

			udtFileInfo info;
			info.Name = udtString::NewClone(query.PersistAllocator, dirEntry->d_name);
			info.Path = udtString::NewCloneFromRef(query.PersistAllocator, filePath);
			info.Size = fileSize;
			query.Files.Add(info);
		}

		closedir(dirHandle);
	}

	return errorCount == 0;
}

static u64 GetFileSize(const char* filePath)
{
	struct stat st = {};
	if(stat(filePath, &st) != 0 ||
		st.st_size <= 0)
	{
		return 0;
	}

	return (u64)st.st_size;
}

static udtString GetFileName(udtVMLinearAllocator& allocator, const char* filePath)
{
	const udtString path = udtString::NewConstRef(filePath);
	u32 index = 0;
	if(udtString::FindLastCharacterMatch(index, path, '/') &&
		index + 1 < path.GetLength())
	{
		return udtString::NewClone(allocator, filePath + index);
	}

	return udtString::NewClone(allocator, filePath);
}

void AddSingleFile(udtFileListQuery& query, const char* filePath)
{
	udtFileInfo file;
	file.Name = GetFileName(query.PersistAllocator, filePath);
	file.Path = udtString::NewClone(query.PersistAllocator, filePath);
	file.Size = GetFileSize(filePath);
	query.Files.Add(file);
}


#endif
