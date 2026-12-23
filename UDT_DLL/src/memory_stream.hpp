#pragma once


#include "stream.hpp"
#include "array.hpp"


struct udtReadOnlyMemoryStream : udtStream
{
public:
	udtReadOnlyMemoryStream();
	~udtReadOnlyMemoryStream();

	bool   Open(const void* buffer, u32 byteCount);

	bool   IsOpen() const override { return _buffer != NULL && _byteCount > 0; }
	u32    Read(void* dstBuff, u32 elementSize, u32 count) override;
	u32    Write(const void* srcBuff, u32 elementSize, u32 count) override;
	s32	   Seek(s32 offset, udtSeekOrigin::Id origin) override;
	s32	   Offset() const override;
	u64    Length() const override;
	s32    Close() override;

private:
	s32    SetOffsetIfValid(s32 newOffset);

	const u8* _buffer;
	u32 _byteCount;
	u32 _readIndex;
};

struct udtVMMemoryStream : udtStream
{
public:
	udtVMMemoryStream();
	~udtVMMemoryStream();

	u8*    GetBuffer();
	void   Clear();

	bool   IsOpen() const override { return true; }
	u32    Read(void* dstBuff, u32 elementSize, u32 count) override;
	u32    Write(const void* srcBuff, u32 elementSize, u32 count) override;
	s32	   Seek(s32 offset, udtSeekOrigin::Id origin) override;
	s32	   Offset() const override;
	u64    Length() const override;
	s32    Close() override;

private:
	s32    SetOffsetIfValid(s32 newOffset);

	udtVMArray<u8> _buffer { "VMMemoryStream::Buffer" };
	u32 _offset;
};
