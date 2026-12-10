//
//  dataBuffer.cpp
//  AArch64-Explore
//
//  Created by Maynard Handley on 10/14/21.
//

#include <stdio.h>
#include <stdlib.h>
#include <cassert>
#include "dataBuffer.h"
//=============================================================================

void* AllocateDataBuffer(size_t size, DataBufferType type){
	// 这里的 size 单位为字节。对于某些用途（例如每页仅填充一个条目），
	// 我们可能还需要单独计算 entryCount。
	if(size==0) size=kDefaultDataBufferSize;
	
	// 注意下面看似奇怪的 () 会强制 new 将数组初始化为零。
	char* byteArray=new char[size](); //reinterpret_cast<char*>( calloc( size, sizeof(char) ));
	if(byteArray==NULL){printf("AllocateDataBuffer failed."); exit(1);}
	// 注意我们从不释放（free[]）这块内存...
	
	// 检查缓冲区是否按页对齐。
	// 默认应当已对齐，但如果更换了内存分配器，需要在此处添加强制对齐代码。
	u_int64_t const k16kPageMask=(1<<14)-1;
	assert( (reinterpret_cast<u_int64_t>(byteArray)&k16kPageMask) ==0 );
	
	switch(type){
	case kZeroFill:
		break;
	default:
// 真的需要关心缓冲区类型和可变大小吗？我记得这些工作实际上都是在
// 其他 C++ 文件而非汇编中完成的。
		printf("AllocateDataBuffer unexpected buffer type");
		exit(1);
	}
	return reinterpret_cast<void*>(byteArray);
}
//=============================================================================
