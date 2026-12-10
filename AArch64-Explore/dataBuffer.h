//
//  dataBuffer.h
//  AArch64-Explore
//
//  Created by Maynard Handley on 10/14/21.
//

#ifndef dataBuffer_h
#define dataBuffer_h
#include <cstddef>
#include "General.h"

//=============================================================================
#pragma mark Introduction
/*
	我们在各类基准测试和实验中经常需要一两个数据缓冲区。
*/

enum DataBufferType{
	kZeroFill=0,		// 可能会被内存压缩？
	krandomDataFill,	// 应该不可压缩
	kLinearPointers	// 指针数组，每个元素指向下一个线性条目
/*
		线性缓冲区
		步长缓冲区减 1
		步长缓冲区减 9
		随机页内的相同随机偏移
		随机页内的不同随机偏移
		完全随机缓冲区
		以及填充指针或全零的缓冲区（用于测试快速零读/写优化）
*/
};
	
auto const kDefaultDataBufferSize=256_MiB;
auto const kDefaultDataBufferSizeMask=0x0FFFFFFF; // 28 位掩码
void* AllocateDataBuffer(size_t size=0, DataBufferType type=kZeroFill);

//=============================================================================
#endif /* dataBuffer_h */
