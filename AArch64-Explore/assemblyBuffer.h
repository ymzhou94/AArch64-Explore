//
//  assemblyBuffer.h
//  AArch64-Explore
//
//  Created by Maynard Handley on 10/13/21.
//

#ifndef assemblyBuffer_h
#define assemblyBuffer_h
#include <sys/mman.h>

//=============================================================================
#pragma mark Introduction
/*
	来自 Dougall 的一段巧妙代码：创建一个具备 macOS 权限的缓冲区，
	允许我们在其中动态生成汇编函数并直接执行。
 */

inline void* CreateAssemblyBuffer(){
	return mmap(NULL, 0x400000,
	  PROT_READ | PROT_WRITE | PROT_EXEC,
	  MAP_ANON | MAP_PRIVATE | MAP_JIT,   -1, 0);
}

//=============================================================================

#endif /* assemblyBuffer_h */
