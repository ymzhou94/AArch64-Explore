//
//  CProbeStream.cpp
//  AArch64-Explore
//
//  由 Maynard Handley 创建于 10/22/21。
//

/*
	此文件包含两个探测测试（probe）：
	第一个是 McCalpin 经典的 STREAM 基准测试，仅做了最少量的修改，
	使其能够编译并具有实用价值（足够大的数据规模）。

	第二个是我的变体版本；思路相同，但在一系列不同大小的内存区域上运行，
	以便我们能观察到从各级缓存直到 DRAM 的带宽变化。
	没错，第二个版本由一堆杂乱无章、互相指向的 C++ 元素拼凑而成，结构非常松散！
	随着不断添加新功能，我重构了三次，但实在提不起兴趣再做一次重构来清理它了。
*/
#include <algorithm>
#include <numeric>
#include <assert.h>
#include <array>

#include <Accelerate/Accelerate.h>

#include "General.h"
#include "Probes.h"
#include "m1cycles.h"

//不知出于什么原因，某些（并未在任何地方定义过的……）内联汇编
// 在开启优化编译时能被 Clang 接受，而在 Debug 编译下却无法通过。
// 我没时间在这种破事上浪费精力，所以干脆图省事，在它碍事时将其屏蔽掉。
#define ALLOW_ASM 0

//=============================================================================

void PerformStreamProbe(){
/*
	本质上这就是 John D. McCalpin 的 STREAM 基准测试，但我删掉了各种
	我不关心的杂项代码，比如 OMP 支持。
	这些测试结果应当与标准 STREAM 结果具有可比性。

	我把它们包含进来主要是为了作对比。
	如果你想在除 M1 之外的其他设备上运行它，你需要自行设计合适的计时方案；
	我这里只是简单地使用了周期计数，并假设 P-core 运行在最高频率下。
	你真正想运行的探测测试，大概是那些能针对各种不同访存模式
	生成带宽曲线的变体版本。
	
	下面的结果显示所有访存模式下的带宽都约为 60GB/s。
	考虑到 SLC 的大小，你可能会觉得 10MB 的缓冲区太小了；我把它增大到
	40MB，测得的结果是一样的。
 */

# define HLINE "-------------------------------------------------------------\n"

	const int NTIMES=10;
	const int STREAM_ARRAY_SIZE=10000000; //10,000,000
	const int OFFSET=0;
	typedef double STREAM_TYPE;

	static STREAM_TYPE
		a[(STREAM_ARRAY_SIZE+OFFSET)*6],
		b[STREAM_ARRAY_SIZE+OFFSET		+10000],
		c[STREAM_ARRAY_SIZE+OFFSET		+10000];

	static double
	    avgtime[4] = {0},
		maxtime[4] = {0},
		mintime[4] = {FLT_MAX,FLT_MAX,FLT_MAX,FLT_MAX};
	STREAM_TYPE	const scalar=3.0;

	static char	const* label[4] =
	    {"Copy:      ", "Scale:     ", "Add:       ", "Triad:     "};

	static double	bytes[4] = {
		2 * sizeof(STREAM_TYPE) * STREAM_ARRAY_SIZE,
		2 * sizeof(STREAM_TYPE) * STREAM_ARRAY_SIZE,
		3 * sizeof(STREAM_TYPE) * STREAM_ARRAY_SIZE,
		3 * sizeof(STREAM_TYPE) * STREAM_ARRAY_SIZE };

	{
    int			BytesPerWord;

    printf(HLINE);
    printf("STREAM version $Revision: 5.10 $\n");
    printf(HLINE);
    BytesPerWord = sizeof(STREAM_TYPE);
    printf("This system uses %d bytes per array element.\n",
	BytesPerWord);

    printf(HLINE);

    printf("Array size = %llu (elements), Offset = %d (elements)\n" , (unsigned long long) STREAM_ARRAY_SIZE, OFFSET);
    printf("Memory per array = %.1f MiB (= %.1f GiB).\n",
	BytesPerWord * ( (double) STREAM_ARRAY_SIZE / 1024.0/1024.0),
	BytesPerWord * ( (double) STREAM_ARRAY_SIZE / 1024.0/1024.0/1024.0));
    printf("Total memory required = %.1f MiB (= %.1f GiB).\n",
	(3.0 * BytesPerWord) * ( (double) STREAM_ARRAY_SIZE / 1024.0/1024.),
	(3.0 * BytesPerWord) * ( (double) STREAM_ARRAY_SIZE / 1024.0/1024./1024.));
    printf("Each kernel will be executed %d times.\n", NTIMES);
    printf(" The *best* time for each kernel (excluding the first iteration)\n");
    printf(" will be used to compute the reported bandwidth.\n");
    printf(HLINE);
    }

    for (int j=0; j<STREAM_ARRAY_SIZE; j++) {
	    a[j] = 1.0; b[j] = 2.0; c[j] = 0.0;
	}

    /*	--- 主循环 --- 将测试用例重复执行 NTIMES 次 --- */
    PerformanceCounters pc;
    double cycles[4][NTIMES];
    
    for(int k=0; k<NTIMES; k++){
    	//Copy（复制）
		pc=get_counters();
		for(int j=0; j<STREAM_ARRAY_SIZE; j++)
	    	c[j] = a[j];
		pc-=get_counters();
		cycles[0][k]=pc.cycles();

		//Scale（缩放）
		pc=get_counters();
		for(int j=0; j<STREAM_ARRAY_SIZE; j++)
		    b[j] = scalar*c[j];
		pc-=get_counters();
		cycles[1][k]=pc.cycles();

		//Add（加法）
		pc=get_counters();
		for(int j=0; j<STREAM_ARRAY_SIZE; j++)
		    c[j] = a[j]+b[j];
		pc-=get_counters();
		cycles[2][k]=pc.cycles();
	
		//Triad（三元乘加）
		pc=get_counters();
		for(int j=0; j<STREAM_ARRAY_SIZE; j++)
		    a[j] = b[j] + scalar*c[j];
		pc-=get_counters();
		cycles[3][k]=pc.cycles();
	}

    /*	--- 汇总 --- */

    for(int k=1; k<NTIMES; k++){ // 注意：跳过第一次迭代
		for(int j=0; j<4; j++){
			avgtime[j]+=cycles[j][k];
			mintime[j] =min(mintime[j], cycles[j][k]);
			maxtime[j] =max(maxtime[j], cycles[j][k]);
		}
	}
	for(int j=0; j<4; j++){
		const double cyclesToSec=1/3.2E9;
		avgtime[j]*=cyclesToSec/(NTIMES-1);
		maxtime[j]=mintime[j]/STREAM_ARRAY_SIZE;//*=cyclesToSec;
		mintime[j]*=cyclesToSec;
	}
		
    
    printf("Function    Best Rate GB/s  Avg time     Min time     cyc/elem \n");
    for(int j=0; j<4; j++) {
		printf("%s%12.1f  %11.6f  %11.6f  %11.6f\n", label[j],
	       1.0E-09 * bytes[j]/mintime[j],
	       avgtime[j],
	       mintime[j],
	       maxtime[j]);
    }
    printf(HLINE);
}
//=============================================================================
//=============================================================================

//我从 double 切换到了 uint64_t。
// 这不会影响带宽，但能让其他操作更易于编写代码。
//const int STREAM_ARRAY_SIZE=70_M+8; //7000 万个元素，即使单个数组也覆盖了 0.5GB
const int STREAM_ARRAY_SIZE=(34179*16_kiB+11*64+16)/8; //7000 万个元素，即使单个数组也覆盖了 0.5GB

typedef uint64_t STREAM_TYPE;

struct PerformBandwidthStruct{
	typedef void (PerformBandwidthStruct::*testMemberFn)(size_t arrayLength);

	array<STREAM_TYPE,STREAM_ARRAY_SIZE> a, b, c, d;
	STREAM_TYPE scalar;

	vector<size_t> arrayLengths;
	vector<int>    innerCount;

	//.........................................................................
	PerformBandwidthStruct(bool fAllZeros=false){
		//用某些数值填充数组。
		if(fAllZeros){
			a.fill(0); b.fill(0); c.fill(0); d.fill(0);
			scalar=0;
		}else{
			a.fill(1); b.fill(2); c.fill(3); d.fill(4);
			scalar=5;
		};

		//创建一个等比数列的长度序列用于测试，以覆盖
		// 从 L1 内部一直到 DRAM 的范围。
		for(auto length=1024; length<STREAM_ARRAY_SIZE; ){
			arrayLengths.push_back(length);
			
			//我们希望通过内层计数来均摊性能计数器调用的开销；
			// 外层计数则用于统计。
			auto ic=max<int>(1, 10_M/length);
			innerCount.push_back(ic);
			
			//增大 length 并向上对齐到 cache line 长度。
			length*=1.4;
			length=length+8-(length%8);
		};
	};
	//-------------------------------------------------------------------------
/*	我们想要测试缓存相联度（cache associativity）。
	思路是以不同的步长间隔执行加载（load）操作，并观察带宽如何变化。
	假设如果相联度为 4，且 cache line 大小为 64B，
	那么间隔为 64B 的加载操作可以以每周期 4 次的速率运行（实际上最多为 3 次，
	并且还可能因 bank 冲突而进一步降低）；
	而如果加载操作间隔为 128B=2*64B，则可能的最大速率为每周期 2 次；
	如果加载操作间隔为 256B=4*64B，则可能的最大速率为每周期 1 次。
	
	我们有 2048 个 cache line，即 1024 个双倍行和 512 个四倍行。
	我们可以把代码展开到相当大的倍数，比如在保持 cache 命中的同时展开 128 倍。
	我们要测试的一些操作具有受限的寻址偏移范围，本质上是形如 [x, #] 的地址，
	其中 # 的取值范围大约为 -1024 到 992。
	为了解决这个问题，我们首先将基地址偏移 1024，然后使用形如
	ld [x, #]
	的指令骨架。
	其中，如果步长（skip）为 256，我们能做到的最好范围就是
	-4..3 (-1024..768)
	
	这为我们提供了一个包含 8 条加载指令的骨架，它适用于所有我们关注的形式，
	之后只需递增基地址即可。
	16 个这样的（骨架+地址更新）组合就构成了包含 128 个表项的内层循环片段。
	
	在汇编中，我们使用 clobber 形式（末尾的 :"1"）来表明我们正在覆写
	寄存器 w/x1。语法上既不允许写 "w1" 也不允许写 "x1"！
	为了使用模板参数 N，我们需要指明输入值 N 是一个常量参数。
	[N] "n" (N) 这一行就是做这件事的。
	第一个 [N] 表示我们希望在汇编中通过名称 [N] 来使用该参数，
	第二个 "n" 表示它是一个编译期（COMPILE-TIME）常量（因此可以用作偏移量），
	最后的 (N) 告诉编译器将什么（即编译器变量 N）与汇编变量（即 %1，亦即 %[N]）关联起来。
*/

#define kLSULoopCount (1000*1000*1)
#define SKELETON8								\
			asm volatile(						\
			"ldrb w1, [%0, #0* %[N] ] \n\t"		\
			"ldrb w1, [%0, #1* %[N] ] \n\t"		\
			"ldrb w1, [%0, #2* %[N] ] \n\t"		\
			"ldrb w1, [%0, #3* %[N] ] \n\t"		\
												\
			"ldrb w1, [%0, #4* %[N] ] \n\t"		\
			"ldrb w1, [%0, #5* %[N] ] \n\t"		\
			"ldrb w1, [%0, #6* %[N] ] \n\t"		\
			"ldrb w1, [%0, #7* %[N] ] \n\t"		\
			::[addr0] "r" (addr0), [N] "n" (N)	\
			: "1"								\
			); addr0+=8*N;
//N 表示相邻两次加载操作之间的距离。
//依次遍历 0, 1, 2, 4, 8, 16, 32, 64, 128, 256 B 的步长。
template<int N>
void TestLD_B(size_t){
		auto loopCount=1*kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+0,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};

#undef SKELETON8
#define SKELETON8								\
			asm volatile(						\
			"ldrh w1, [%0, #0* %[N] ] \n\t"		\
			"ldrh w1, [%0, #1* %[N] ] \n\t"		\
			"ldrh w1, [%0, #2* %[N] ] \n\t"		\
			"ldrh w1, [%0, #3* %[N] ] \n\t"		\
												\
			"ldrh w1, [%0, #4* %[N] ] \n\t"	\
			"ldrh w1, [%0, #5* %[N] ] \n\t"	\
			"ldrh w1, [%0, #6* %[N] ] \n\t"	\
			"ldrh w1, [%0, #7* %[N] ] \n\t"	\
			::[addr0] "r" (addr0), [N] "n" (N)	\
			: "1"								\
			); addr0+=8*N;

//N 表示相邻两次加载操作之间的距离。
//依次遍历 0, 1, 2, 4, 8, 16, 32, 64, 128, 256 B 的步长。
template<int N>
void TestLD_H(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+0,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};

#undef SKELETON8
#define SKELETON8								\
			asm volatile(						\
			"ldr w1, [%0, #0* %[N] ] \n\t"		\
			"ldr w1, [%0, #1* %[N] ] \n\t"		\
			"ldr w1, [%0, #2* %[N] ] \n\t"		\
			"ldr w1, [%0, #3* %[N] ] \n\t"		\
												\
			"ldr w1, [%0, #4* %[N] ] \n\t"	\
			"ldr w1, [%0, #5* %[N] ] \n\t"	\
			"ldr w1, [%0, #6* %[N] ] \n\t"	\
			"ldr w1, [%0, #7* %[N] ] \n\t"	\
			::[addr0] "r" (addr0), [N] "n" (N)	\
			: "1"								\
			); addr0+=8*N;

//N 表示相邻两次加载操作之间的距离。
//依次遍历 0, 1, 2, 4, 8, 16, 32, 64, 128, 256 B 的步长。
template<int N>
void TestLD_W(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+0,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};

#undef SKELETON8
#define SKELETON8								\
			asm volatile(						\
			"ldr x1, [%0, #0* %[N] ] \n\t"		\
			"ldr x1, [%0, #1* %[N] ] \n\t"		\
			"ldr x1, [%0, #2* %[N] ] \n\t"		\
			"ldr x1, [%0, #3* %[N] ] \n\t"		\
												\
			"ldr x1, [%0, #4* %[N] ] \n\t"		\
			"ldr x1, [%0, #5* %[N] ] \n\t"		\
			"ldr x1, [%0, #6* %[N] ] \n\t"		\
			"ldr x1, [%0, #7* %[N] ] \n\t"		\
			::[addr0] "r" (addr0), [N] "n" (N)	\
			: "1"								\
			); addr0+=8*N;

//N 表示相邻两次加载操作之间的距离。
//依次遍历 0, 1, 2, 4, 8, 16, 32, 64, 128, 256 B 的步长。
template<int N>
void TestLD_X(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+0,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};

#undef SKELETON8
#define SKELETON8								\
			asm volatile(						\
			"ldr q1, [%0, #0* %[N] ] \n\t"		\
			"ldr q1, [%0, #1* %[N] ] \n\t"		\
			"ldr q1, [%0, #2* %[N] ] \n\t"		\
			"ldr q1, [%0, #3* %[N] ] \n\t"		\
												\
			"ldr q1, [%0, #4* %[N] ] \n\t"		\
			"ldr q1, [%0, #5* %[N] ] \n\t"		\
			"ldr q1, [%0, #6* %[N] ] \n\t"		\
			"ldr q1, [%0, #7* %[N] ] \n\t"		\
			::[addr0] "r" (addr0), [N] "n" (N)	\
			: "1"								\
			); addr0+=8*N;

//N 表示相邻两次加载操作之间的距离。
//依次遍历 0, 1, 2, 4, 8, 16, 32, 64, 128, 256 B 的步长。
template<int N>
void TestLD_Q(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+0,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};

#undef SKELETON8
#define SKELETON8								\
			asm volatile(						\
			"ldp x1, x2, [%0, #-4* %[N] ] \n\t"	\
			"ldp x1, x2, [%0, #-3* %[N] ] \n\t"	\
			"ldp x1, x2, [%0, #-2* %[N] ] \n\t"	\
			"ldp x1, x2, [%0, #-1* %[N] ] \n\t"	\
												\
			"ldp x1, x2, [%0, #0* %[N] ] \n\t"	\
			"ldp x1, x2, [%0, #1* %[N] ] \n\t"	\
			"ldp x1, x2, [%0, #2* %[N] ] \n\t"	\
			"ldp x1, x2, [%0, #3* %[N] ] \n\t"	\
			::[addr0] "r" (addr0), [N] "n" (N)	\
			: "1", "2"							\
			); addr0+=8*N;

#if ALLOW_ASM

//N 表示相邻两次加载操作之间的距离。
//依次遍历 0, 1, 2, 4, 8, 16, 32, 64, 128, 256 B 的步长。
template<int N>
void TestLD_P(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+4*N,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};

#undef SKELETON8
#define SKELETON8								\
			asm volatile (						\
			"ldp x1, x2, [%[addr0], #-2* %[N] ] \n\t"	\
			"ldp x1, x2, [%[addr0], #-1* %[N] ] \n\t"	\
			"ldp x1, x2, [%[addr0], #0* %[N] ] \n\t"	\
			"ldp x1, x2, [%[addr0], #1* %[N] ] \n\t"	\
														\
			"ldp x1, x2, [%[addr1], #-2* %[N] ] \n\t"	\
			"ldp x1, x2, [%[addr1], #-1* %[N] ] \n\t"	\
			"ldp x1, x2, [%[addr1], #0* %[N] ] \n\t"	\
			"ldp x1, x2, [%[addr1], #1* %[N] ] \n\t"	\
			::[addr0] "r" (addr0), [addr1] "r" (addr1), [N] "n" (N)	\
			: "1", "2"							\
			); addr0+=8*N; addr1+=8*N;

//这是 P_256 情况的特化版本，因为 LDP 受限的地址偏移范围
// 无法覆盖 256 的步长范围。
//我们通过使用两个相差 1024 偏移量的基址寄存器来解决该问题。
//这样做虽然可行，但会引入额外开销（如果仅仅是加法指令本应能被隐藏，
// 但编译器试图使用过多寄存器，导致寄存器溢出，从而在内层循环中引入了 4 次额外的加载）。
//归根结底，下面这个版本展示了 256 步长下的数据点，但不应将其用于
// 其他的 P 测试用例，因为它在内层循环中额外增加了 4/(64+4)=1/17 的加载工作量。
//N 表示相邻两次加载操作之间的距离。
//依次遍历 0, 1, 2, 4, 8, 16, 32, 64, 128, 256 B 的步长。
template<>
void TestLD_P<256>(size_t){
		auto N=256;
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+2*N,
			 addr0=addrA,
			 addr1=addrA+4*N;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA; addr1=addrA+4*N;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};
#endif //ALLOW_ASM

//我找不到任何关于 Apple Clang 如何在 clobber 列表中指定
// 向量寄存器的文档。
//幸运的是这对当前代码并无影响，但后续应该修复。
#undef SKELETON8
#define SKELETON8								\
			asm volatile(						\
			"ldp q1, q2, [%0, #-4* %[N] ] \n\t"	\
			"ldp q1, q2, [%0, #-3* %[N] ] \n\t"	\
			"ldp q1, q2, [%0, #-2* %[N] ] \n\t"	\
			"ldp q1, q2, [%0, #-1* %[N] ] \n\t"	\
												\
			"ldp q1, q2, [%0, #0* %[N] ] \n\t"	\
			"ldp q1, q2, [%0, #1* %[N] ] \n\t"	\
			"ldp q1, q2, [%0, #2* %[N] ] \n\t"	\
			"ldp q1, q2, [%0, #3* %[N] ] \n\t"	\
			::[addr0] "r" (addr0), [N] "n" (N)	\
			: "1", "2"							\
			); addr0+=8*N;

//N 表示相邻两次加载操作之间的距离。
//依次遍历 0, 1, 2, 4, 8, 16, 32, 64, 128, 256 B 的步长。
template<int N>
void TestLD_PQ(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+4*N,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};


#undef SKELETON8
#define SKELETON8								\
			asm volatile(						\
			"ldr x1, [%0, #0* %[N] ] \n\t"		\
			"ldr x1, [%0, #1* %[N] ] \n\t"		\
			"ldr x1, [%0, #2* %[N] ] \n\t"		\
			"ldr x1, [%0, #3* %[N] ] \n\t"		\
												\
			"ldr x1, [%0, #4* %[N] ] \n\t"	\
			"ldr x1, [%0, #5* %[N] ] \n\t"	\
			"ldr x1, [%0, #6* %[N] ] \n\t"	\
			"ldr x1, [%0, #7* %[N] ] \n\t"	\
			::[addr0] "r" (addr0), [N] "n" (N)	\
			: "1"								\
			); addr0+=8*N;

//N 表示相邻两次加载操作之间的距离。
//依次遍历 0, 1, 2, 4, 8, 16, 32, 64, 128, 256 B 的步长。
template<int N>
void TestLD_X1(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+64-1,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};

#undef SKELETON8
#define SKELETON8								\
			asm volatile(						\
			"ldr q1, [%0, #0* %[N] ] \n\t"		\
			"ldr q1, [%0, #1* %[N] ] \n\t"		\
			"ldr q1, [%0, #2* %[N] ] \n\t"		\
			"ldr q1, [%0, #3* %[N] ] \n\t"		\
												\
			"ldr q1, [%0, #4* %[N] ] \n\t"	\
			"ldr q1, [%0, #5* %[N] ] \n\t"	\
			"ldr q1, [%0, #6* %[N] ] \n\t"	\
			"ldr q1, [%0, #7* %[N] ] \n\t"	\
			::[addr0] "r" (addr0), [N] "n" (N)	\
			: "1"								\
			); addr0+=8*N;

//N 表示相邻两次加载操作之间的距离。
//依次遍历 0, 1, 2, 4, 8, 16, 32, 64, 128, 256 B 的步长。
template<int N>
void TestLD_Q1(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+64-8,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};


//我找不到任何关于 Apple Clang 如何在 clobber 列表中指定
// 向量寄存器的文档。
//幸运的是这对当前代码并无影响，但后续应该修复。
#undef SKELETON8
#define SKELETON8								\
			asm volatile(						\
			"ldp q1, q2, [%0, #-4* %[N] ] \n\t"	\
			"ldp q1, q2, [%0, #-3* %[N] ] \n\t"	\
			"ldp q1, q2, [%0, #-2* %[N] ] \n\t"	\
			"ldp q1, q2, [%0, #-1* %[N] ] \n\t"	\
												\
			"ldp q1, q2, [%0, #0* %[N] ] \n\t"	\
			"ldp q1, q2, [%0, #1* %[N] ] \n\t"	\
			"ldp q1, q2, [%0, #2* %[N] ] \n\t"	\
			"ldp q1, q2, [%0, #3* %[N] ] \n\t"	\
			::[addr0] "r" (addr0), [N] "n" (N)	\
			: "1", "2"							\
			); addr0+=8*N;

//N 表示相邻两次加载操作之间的距离。
//依次遍历 0, 1, 2, 4, 8, 16, 32, 64, 128, 256 B 的步长。
template<int N>
void TestLD_PQ1(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+1024+64-1,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};

#undef SKELETON8

#define SKELETON8								\
			asm volatile(						\
			"ldr q1, [%0, #0* %[N] ] \n\t"		\
			"ldr q1, [%0, #0* %[N] +%[K] ] \n\t"\
			"ldr q1, [%0, #1* %[N] ] \n\t"		\
			"ldr q1, [%0, #1* %[N] +%[K] ] \n\t"\
												\
			"ldr q1, [%0, #2* %[N] ] \n\t"		\
			"ldr q1, [%0, #2* %[N] +%[K] ] \n\t"\
			"ldr q1, [%0, #3* %[N] ] \n\t"		\
			"ldr q1, [%0, #3* %[N] +%[K] ] \n\t"\
			::[addr0] "r" (addr0), [N] "n" (N), [K] "n" (16)	\
			: "1"								\
			); addr0+=4*N;

//N 表示相邻两次加载操作之间的距离。
//依次遍历 0, 1, 2, 4, 8, 16, 32, 64, 128, 256 B 的步长。
template<int N>
void TestLD_QA(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+0,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};
	//.........................................................................

//请记住，如果我们读取尚未被当前进程初始化的寄存器，
// 性能将会变慢（触发安全异常）。
//只要我们只使用上面加载测试触及过的寄存器，并且始终在
// 存储（store）测试之前执行加载（load）测试，就不会有问题。
//N 表示相邻两次加载操作之间的距离。
//依次遍历 0, 1, 2, 4, 8, 16, 32, 64, 128, 256 B 的步长。

#undef SKELETON8
#define SKELETON8								\
			asm volatile(						\
			"strb w1, [%0, #0* %[N] ] \n\t"		\
			"strb w1, [%0, #1* %[N] ] \n\t"		\
			"strb w1, [%0, #2* %[N] ] \n\t"		\
			"strb w1, [%0, #3* %[N] ] \n\t"		\
												\
			"strb w1, [%0, #4* %[N] ] \n\t"		\
			"strb w1, [%0, #5* %[N] ] \n\t"		\
			"strb w1, [%0, #6* %[N] ] \n\t"		\
			"strb w1, [%0, #7* %[N] ] \n\t"		\
			::[addr0] "r" (addr0), [N] "n" (N)	\
			); addr0+=8*N;
template<int N>
void TestST_B(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+0,
			 addr0=addrA;
/*
		//确保寄存器不是未初始化状态（避免安全机制导致降速）！
		asm volatile(
		"ldp q1, q2, [%0, #-4* %[N] ] \n\t"
		::[addr0] "r" (addr0), [N] "n" (N)
		: "1", "2"
*/
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};

#undef SKELETON8
#define SKELETON8								\
			asm volatile(						\
			"str q1, [%0, #0* %[N] ] \n\t"		\
			"str q1, [%0, #1* %[N] ] \n\t"		\
			"str q1, [%0, #2* %[N] ] \n\t"		\
			"str q1, [%0, #3* %[N] ] \n\t"		\
												\
			"str q1, [%0, #4* %[N] ] \n\t"		\
			"str q1, [%0, #5* %[N] ] \n\t"		\
			"str q1, [%0, #6* %[N] ] \n\t"		\
			"str q1, [%0, #7* %[N] ] \n\t"		\
			::[addr0] "r" (addr0), [N] "n" (N)	\
			); addr0+=8*N;
template<int N>
void TestST_Q(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+0,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};

template<int N>
void TestST_Q1(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+64-1,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};

#undef SKELETON8
#define SKELETON8								\
			asm volatile(						\
			"stp q1, q2, [%0, #-4* %[N] ] \n\t"	\
			"stp q1, q2, [%0, #-3* %[N] ] \n\t"	\
			"stp q1, q2, [%0, #-2* %[N] ] \n\t"	\
			"stp q1, q2, [%0, #-1* %[N] ] \n\t"	\
												\
			"stp q1, q2, [%0, #0* %[N] ] \n\t"	\
			"stp q1, q2, [%0, #1* %[N] ] \n\t"	\
			"stp q1, q2, [%0, #2* %[N] ] \n\t"	\
			"stp q1, q2, [%0, #3* %[N] ] \n\t"	\
			::[addr0] "r" (addr0), [N] "n" (N)	\
			); addr0+=8*N;
template<int N>
void TestST_PQ(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+1024,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};

template<int N>
void TestST_PQ1(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+1024+63-1,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};
	//.........................................................................

#undef SKELETON8
#define SKELETON8								\
			asm volatile(						\
			"strb w2, [%0, #0* %[N] ] \n\t"		\
			"ldrb w1, [%0, #1* %[N] ] \n\t"		\
			"strb w2, [%0, #2* %[N] ] \n\t"		\
			"ldrb w1, [%0, #3* %[N] ] \n\t"		\
												\
			"strb w2, [%0, #4* %[N] ] \n\t"		\
			"ldrb w1, [%0, #5* %[N] ] \n\t"		\
			"strb w2, [%0, #6* %[N] ] \n\t"		\
			"ldrb w1, [%0, #7* %[N] ] \n\t"		\
			::[addr0] "r" (addr0), [N] "n" (N)	\
			: "1"								\
			); addr0+=8*N;
template<int N>
void TestSTLD_B(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+0,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};

#undef SKELETON8
#define SKELETON8								\
			asm volatile(						\
			"str q2, [%0, #0* %[N] ] \n\t"		\
			"ldr q1, [%0, #1* %[N] ] \n\t"		\
			"str q2, [%0, #2* %[N] ] \n\t"		\
			"ldr q1, [%0, #3* %[N] ] \n\t"		\
												\
			"str q2, [%0, #4* %[N] ] \n\t"		\
			"ldr q1, [%0, #5* %[N] ] \n\t"		\
			"str q2, [%0, #6* %[N] ] \n\t"		\
			"ldr q1, [%0, #7* %[N] ] \n\t"		\
			::[addr0] "r" (addr0), [N] "n" (N)	\
			: "1"								\
			); addr0+=8*N;
template<int N>
void TestSTLD_Q(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+0,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};

#undef SKELETON8
#define SKELETON8								\
			asm volatile(						\
			"str q2, [%0, #0* %[N] ] \n\t"		\
			"str q2, [%0, #1* %[N] ] \n\t"		\
			"ldr q1, [%0, #2* %[N] ] \n\t"		\
			"ldr q1, [%0, #3* %[N] ] \n\t"		\
												\
			"str q2, [%0, #4* %[N] ] \n\t"		\
			"str q2, [%0, #5* %[N] ] \n\t"		\
			"ldr q1, [%0, #6* %[N] ] \n\t"		\
			"ldr q1, [%0, #7* %[N] ] \n\t"		\
			::[addr0] "r" (addr0), [N] "n" (N)	\
			: "1"								\
			); addr0+=8*N;
template<int N>
void TestSTLD_QA(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+0,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};

#undef SKELETON8
#define SKELETON8								\
			asm volatile(						\
			"str q2, [%0, #0* %[N] ] \n\t"		\
			"str q2, [%0, #1* %[N] ] \n\t"		\
			"str q2, [%0, #2* %[N] ] \n\t"		\
			"str q2, [%0, #3* %[N] ] \n\t"		\
												\
			"ldr q1, [%0, #4* %[N] ] \n\t"		\
			"ldr q1, [%0, #5* %[N] ] \n\t"		\
			"ldr q1, [%0, #6* %[N] ] \n\t"		\
			"ldr q1, [%0, #7* %[N] ] \n\t"		\
			::[addr0] "r" (addr0), [N] "n" (N)	\
			: "1"								\
			); addr0+=8*N;
template<int N>
void TestSTLD_QB(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+0,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};
	
	#undef SKELETON8
#define SKELETON8								\
			asm volatile(						\
			"strb w2, [%0, #0* %[N] ] \n\t"		\
			"ldrb w1, [%0, #1* %[N] ] \n\t"		\
			"ldrb w1, [%0, #2* %[N] ] \n\t"		\
			"ldrb w1, [%0, #3* %[N] ] \n\t"		\
												\
			"strb w2, [%0, #4* %[N] ] \n\t"		\
			"ldrb w1, [%0, #5* %[N] ] \n\t"		\
			"ldrb w1, [%0, #6* %[N] ] \n\t"		\
			"ldrb w1, [%0, #7* %[N] ] \n\t"		\
			::[addr0] "r" (addr0), [N] "n" (N)	\
			: "1"								\
			); addr0+=8*N;
template<int N>
void TestST1LD3_B(size_t){
		auto loopCount=kLSULoopCount;
		
		auto addr=a.begin();
		auto addrA=reinterpret_cast<byte*>(addr)+0,
			 addr0=addrA;
		for(auto j=0; j<loopCount; j++){
			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
			SKELETON8

			SKELETON8
			SKELETON8
			SKELETON8
	 		SKELETON8

			addr0=addrA;
		}
		//总加载操作次数 = 8*16 *1024 = 128Ki。
		//覆盖的总地址空间 = 8*16*N = 128*N；当 N<=1024 时是安全的。
	};
	//.........................................................................

	void TestReduceNaive(size_t arrayLength){
		STREAM_TYPE sum0=0;
		assume(arrayLength>8);
		for(auto j=0; j<arrayLength; j++){
			sum0+=a[j];
		}
		//强制使用计算结果，防止优化器将这段代码移除。
		NO_OPTIMIZE(sum0==1);
	};

	void TestReducAntiNaive(size_t arrayLength){
		STREAM_TYPE sum0=0, sum1=0;
		assume(arrayLength>8);
		for(auto j=0; j<arrayLength/2; j++){
			sum0+=a[               j];
			sum1+=a[arrayLength/2 +j];
		}
		//强制使用计算结果，防止优化器将这段代码移除。
		NO_OPTIMIZE(sum0+sum1==1);
	};

	void TestReduce8Wide(size_t arrayLength){
		//并行执行 8 路归约以避免串行化。
		//（这段代码会编译为 4 组 load pair 指令）
		// 同时希望它不会被向量化，因为向量化并非我们当前要测试的内容。
		//（如果未来的核心在 load/store 上超过 4 路宽度，需要提高此并行路数！）
		STREAM_TYPE sum0=0, sum1=0, sum2=0, sum3=0,
					sum4=0, sum5=0, sum6=0, sum7=0;

		assume(arrayLength>8);
		for(auto j=0; j<arrayLength; j+=8){
			sum0+=a[j+0];
			sum1+=a[j+1];
			sum2+=a[j+2];
			sum3+=a[j+3];

			sum4+=a[j+4];
			sum5+=a[j+5];
			sum6+=a[j+6];
			sum7+=a[j+7];
		}
		//强制使用计算结果，防止优化器将这段代码移除。
		NO_OPTIMIZE(sum0+sum1+sum2+sum3+sum4+sum5+sum6+sum7==1);
	};

	void TestReduceSTL(size_t arrayLength){
		STREAM_TYPE sum, sum0=0;

		assume(arrayLength>8);
		sum=accumulate( a.begin(), a.begin()+arrayLength, sum0);
		NO_OPTIMIZE(sum==1);
	}

	void TestLDP(size_t arrayLength){
		auto arrayLength8=arrayLength/8;
		auto addr=a.begin();
		auto addr0=reinterpret_cast<STREAM_TYPE*>(addr),
			 addr1=addr0+2,
			 addr2=addr0+4,
			 addr3=addr0+6;
		for(auto j=0; j<arrayLength8; j++){
			asm volatile(
			"ldp d0, d1, [%0]\n\t"
			"ldp d0, d1, [%1]\n\t"
			"ldp d0, d1, [%2]\n\t"
			"ldp d0, d1, [%3]\n\t"
			::"r" (addr0), "r" (addr1), "r" (addr2), "r" (addr3)
			);
			addr0+=8;
			addr1+=8;
			addr2+=8;
			addr3+=8;
		}
	};

	void TestLDNP(size_t arrayLength){
		auto arrayLength8=arrayLength/8;
		auto addr=a.begin();
		auto addr0=reinterpret_cast<STREAM_TYPE*>(addr),
			 addr1=addr0+2,
			 addr2=addr0+4,
			 addr3=addr0+6;
		for(auto j=0; j<arrayLength8; j++){
			asm volatile(
			"ldnp d0, d1, [%0]\n\t"
			"ldnp d0, d1, [%1]\n\t"
			"ldnp d0, d1, [%2]\n\t"
			"ldnp d0, d1, [%3]\n\t"
			::"r" (addr0), "r" (addr1), "r" (addr2), "r" (addr3)
			);
			addr0+=8;
			addr1+=8;
			addr2+=8;
			addr3+=8;
		}
	};

	void TestLDPQ(size_t arrayLength){
		auto arrayLength16=arrayLength/16;
		auto addr=a.begin();
		auto addr0=reinterpret_cast<STREAM_TYPE*>(addr),
			 addr1=addr0+4,
			 addr2=addr0+8,
			 addr3=addr0+12;
		for(auto j=0; j<arrayLength16; j++){
			asm volatile(
			"ldp q0, q1, [%0]\n\t"
			"ldp q2, q3, [%1]\n\t"
			"ldp q4, q5, [%2]\n\t"
			"ldp q6, q7, [%3]\n\t"
//			"add.2d v0, v1, v0 \n\t"
//			"add.2d v2, v3, v2 \n\t"
//			"add.2d v4, v5, v4 \n\t"
//			"add.2d v6, v7, v6 \n\t"

			::"r" (addr0), "r" (addr1), "r" (addr2), "r" (addr3)
			);
			addr0+=16;
			addr1+=16;
			addr2+=16;
			addr3+=16;
		}
	};

	void TestLDNPQ(size_t arrayLength){
		auto arrayLength16=arrayLength/16;
		auto addr=a.begin();
		auto addr0=reinterpret_cast<STREAM_TYPE*>(addr),
			 addr1=addr0+4,
			 addr2=addr0+8,
			 addr3=addr0+12;
		for(auto j=0; j<arrayLength16; j++){
			asm volatile(
			"ldnp q0, q1, [%0]\n\t"
			"ldnp q0, q1, [%1]\n\t"
			"ldnp q0, q1, [%2]\n\t"
			"ldnp q0, q1, [%3]\n\t"
			::"r" (addr0), "r" (addr1), "r" (addr2), "r" (addr3)
			);
			addr0+=16;
			addr1+=16;
			addr2+=16;
			addr3+=16;
		}
	};

	void TestReduce2(size_t arrayLength){
		STREAM_TYPE sumA=0, sumB=0;
		arrayLength/=2;
		
		assume(arrayLength>8);
		for(auto j=0; j<arrayLength; j++){
			sumA+=a[j];
			sumB+=b[j];
		}
		//强制使用计算结果，防止优化器将这段代码移除。
		NO_OPTIMIZE(sumA+sumB==1);
	};
	void TestReduce3(size_t arrayLength){
		STREAM_TYPE sumA=0, sumB=0, sumC=0;
		arrayLength/=3;

		assume(arrayLength>8);
		for(auto j=0; j<arrayLength; j++){
			sumA+=a[j];
			sumB+=b[j];
			sumC+=c[j];
		}
		//强制使用计算结果，防止优化器将这段代码移除。
		NO_OPTIMIZE(sumA+sumB+sumC==1);
	};
	void TestReduce4(size_t arrayLength){
		STREAM_TYPE sumA=0, sumB=0, sumC=0, sumD=0;
		arrayLength/=4;

		assume(arrayLength>8);
		for(auto j=0; j<arrayLength; j++){
			sumA+=a[j];
			sumB+=b[j];
			sumC+=c[j];
			sumD+=d[j];
		}
		//强制使用计算结果，防止优化器将这段代码移除。
		NO_OPTIMIZE(sumA+sumB+sumC+sumD==1);
	};
	//.........................................................................

	void PreflightLDPQ(size_t){
		size_t arrayLength=STREAM_ARRAY_SIZE*.9;
		auto arrayLength16=arrayLength/16;
		auto addr=a.begin();
		auto addr0=reinterpret_cast<STREAM_TYPE*>(addr),
			 addr1=addr0+4,
			 addr2=addr0+8,
			 addr3=addr0+12;
		for(auto j=0; j<arrayLength16; j++){
			asm volatile(
			"ldp q0, q1, [%0]\n\t"
			"ldp q2, q3, [%1]\n\t"
			"ldp q4, q5, [%2]\n\t"
			"ldp q6, q7, [%3]\n\t"

			::"r" (addr0), "r" (addr1), "r" (addr2), "r" (addr3)
			);
			addr0+=16;
			addr1+=16;
			addr2+=16;
			addr3+=16;
		}
	};

	void TestFill(size_t arrayLength){
		auto scalar=this->scalar;
		assume(arrayLength>=100);
		for(auto j=0; j<arrayLength; j++){
			a[j]=scalar;
		}
	};

	void TestFill2(size_t arrayLength){
		auto scalar=this->scalar;
		auto a=&this->a[0];
		assume(arrayLength>=100);
		for(auto j=0; j<arrayLength/4; j++){
			*a++=scalar;
			*a++=scalar;
			*a++=scalar;
			*a++=scalar;
		}
	};

	void TestFill3(size_t arrayLength){
		auto scalar=this->scalar;
		auto a=&this->a[0];
		assume(arrayLength>=100);
		for(auto j=0; j<arrayLength/8; j++){
			*a++=scalar;
			*a++=scalar;
			*a++=scalar;
			*a++=scalar;
			*a++=scalar;
			*a++=scalar;
			 a++;
			 a++;
		}
	};

	void TestFillSTL(size_t arrayLength){
		auto scalar=this->scalar;
		fill_n( a.begin(), arrayLength, scalar );
	};
	//.........................................................................

	void TestSTP(size_t arrayLength){
		auto arrayLength8=arrayLength/8;
		auto addr=a.begin();
		auto addr0=reinterpret_cast<STREAM_TYPE*>(addr),
			 addr1=addr0+2,
			 addr2=addr0+4,
			 addr3=addr0+6;
		for(auto j=0; j<arrayLength8; j++){
			asm volatile(
			"stp d0, d1, [%0]\n\t"
			"stp d0, d1, [%1]\n\t"
			"stp d0, d1, [%2]\n\t"
			"stp d0, d1, [%3]\n\t"
			::"r" (addr0), "r" (addr1), "r" (addr2), "r" (addr3)
			);
			addr0+=8;
			addr1+=8;
			addr2+=8;
			addr3+=8;
		}
	};

	void TestSTNP(size_t arrayLength){
		auto arrayLength8=arrayLength/8;
		auto addr=a.begin();
		auto addr0=reinterpret_cast<STREAM_TYPE*>(addr),
			 addr1=addr0+2,
			 addr2=addr0+4,
			 addr3=addr0+6;
		for(auto j=0; j<arrayLength8; j++){
			asm volatile(
			"stnp d0, d1, [%0]\n\t"
			"stnp d0, d1, [%1]\n\t"
			"stnp d0, d1, [%2]\n\t"
			"stnp d0, d1, [%3]\n\t"
			::"r" (addr0), "r" (addr1), "r" (addr2), "r" (addr3)
			);
			addr0+=8;
			addr1+=8;
			addr2+=8;
			addr3+=8;
		}
	};

	void TestSTPQ(size_t arrayLength){
		auto arrayLength16=arrayLength/16;
		auto addr=a.begin();
		auto addr0=reinterpret_cast<STREAM_TYPE*>(addr),
			 addr1=addr0+4,
			 addr2=addr0+8,
			 addr3=addr0+12;
		for(auto j=0; j<arrayLength16; j++){
			asm volatile(
			"stp q0, q1, [%0]\n\t"
			"stp q2, q3, [%1]\n\t"
			"stp q4, q5, [%2]\n\t"
			"stp q6, q7, [%3]\n\t"
			::"r" (addr0), "r" (addr1), "r" (addr2), "r" (addr3)
			);
			addr0+=16;
			addr1+=16;
			addr2+=16;
			addr3+=16;
		}
	};

	void TestSTNPQ(size_t arrayLength){
		auto arrayLength16=arrayLength/16;
		auto addr=a.begin();
		auto addr0=reinterpret_cast<STREAM_TYPE*>(addr),
			 addr1=addr0+4,
			 addr2=addr0+8,
			 addr3=addr0+12;
		for(auto j=0; j<arrayLength16; j++){
			asm volatile(
			"stnp q0, q1, [%0]\n\t"
			"stnp q0, q1, [%1]\n\t"
			"stnp q0, q1, [%2]\n\t"
			"stnp q0, q1, [%3]\n\t"
			::"r" (addr0), "r" (addr1), "r" (addr2), "r" (addr3)
			);
			addr0+=16;
			addr1+=16;
			addr2+=16;
			addr3+=16;
		}
	};

	//.........................................................................

	void TestDCZero(size_t arrayLength){
		const size_t kCacheLineLength=64,
		  kNumLines4=(arrayLength*sizeof(STREAM_TYPE)/kCacheLineLength)/4;
		auto  addr=a.begin();
		byte* addr0=reinterpret_cast<byte*>(addr),
		      *addr1=addr0+kCacheLineLength,
		      *addr2=addr1+kCacheLineLength,
		      *addr3=addr2+kCacheLineLength;
		for(auto j=0; j<kNumLines4; j++){
			asm volatile(
			"dc zva, %0\n\t"
			"dc zva, %1\n\t"
			"dc zva, %2\n\t"
			"dc zva, %3\n\t"
			::"r" (addr0), "r" (addr1), "r" (addr2), "r" (addr3)
			);
			addr0+=kCacheLineLength*4;
			addr1+=kCacheLineLength*4;
			addr2+=kCacheLineLength*4;
			addr3+=kCacheLineLength*4;
		}
	};

	void TestDCZeroWithLoad(size_t arrayLength){
		const size_t kCacheLineLength=64,
		  kNumLines4=(arrayLength*sizeof(STREAM_TYPE)/kCacheLineLength)/4;
		auto  addr=a.begin();
		byte* addr0=reinterpret_cast<byte*>(addr),
		      *addr1=addr0+kCacheLineLength,
		      *addr2=addr1+kCacheLineLength,
		      *addr3=addr2+kCacheLineLength;
		for(auto j=0; j<kNumLines4; j++){
			asm volatile(
			"ldr d0, [%0, #1024]\n\t"
			"ldr d0, [%1, #1024]\n\t"
			"ldr d0, [%2, #1024]\n\t"
			"ldr d0, [%3, #1024]\n\t"
			"dc zva, %0\n\t"
			"dc zva, %1\n\t"
			"dc zva, %2\n\t"
			"dc zva, %3\n\t"
			::"r" (addr0), "r" (addr1), "r" (addr2), "r" (addr3)
			);
			addr0+=kCacheLineLength*4;
			addr1+=kCacheLineLength*4;
			addr2+=kCacheLineLength*4;
			addr3+=kCacheLineLength*4;
		}
	};

	void TestDCZeroWithStore(size_t arrayLength){
		const size_t kCacheLineLength=64,
		  kNumLines4=(arrayLength*sizeof(STREAM_TYPE)/kCacheLineLength)/6;
		auto  addr=a.begin();
		byte* addr0=reinterpret_cast<byte*>(addr),
		      *addr1=addr0+kCacheLineLength,
		      *addr2=addr1+kCacheLineLength,
		      *addr3=addr2+kCacheLineLength;
		for(auto j=0; j<kNumLines4; j++){
			asm volatile(
			"dc zva, %0\n\t"
			"dc zva, %1\n\t"
			"dc zva, %2\n\t"
			"dc zva, %3\n\t"
			::"r" (addr0), "r" (addr1), "r" (addr2), "r" (addr3)
			);
			auto addr4=reinterpret_cast<STREAM_TYPE*>(addr3+kCacheLineLength);
			*addr4++=0;
			*addr4++=0;
			*addr4++=0;
			*addr4++=0;
			*addr4++=0;
			*addr4++=0;
			*addr4++=0;
			*addr4++=0;

			*addr4++=0;
			*addr4++=0;
			*addr4++=0;
			*addr4++=0;
			*addr4++=0;
			*addr4++=0;
			*addr4++=0;
			*addr4++=0;

			addr0+=kCacheLineLength*6;
			addr1+=kCacheLineLength*6;
			addr2+=kCacheLineLength*6;
			addr3+=kCacheLineLength*6;
		}
	};

	void TestDCZeroWithStoreAsm(size_t arrayLength){
		const size_t kCacheLineLength=64,
		  kNumLines4=(arrayLength*sizeof(STREAM_TYPE)/kCacheLineLength)/6;
		auto  addr=a.begin();
		byte* addr0=reinterpret_cast<byte*>(addr),
		      *addr1=addr0+kCacheLineLength,
		      *addr2=addr1+kCacheLineLength,
		      *addr3=addr2+kCacheLineLength,

		      *addr4=addr3+kCacheLineLength;

		for(auto j=0; j<kNumLines4; j++){
			asm volatile(
			"dc zva, %0 \n\t"
			"dc zva, %1 \n\t"
			"dc zva, %2 \n\t"
			"dc zva, %3 \n\t"

			"stp x10,x11, [%4, # 0] \n\t"
			"stp x10,x11, [%4, #16] \n\t"
			"stp x10,x11, [%4, #32] \n\t"
			"stp x10,x11, [%4, #48] \n\t"

			"stp x10,x11, [%4, #64] \n\t"
			"stp x10,x11, [%4, #80] \n\t"
			"stp x10,x11, [%4, #96] \n\t"
			"stp x10,x11, [%4, #112]\n\t"
			::"r" (addr0), "r" (addr1), "r" (addr2), "r" (addr3),
			  "r" (addr4)
			);

			addr0+=kCacheLineLength*6;
			addr1+=kCacheLineLength*6;
			addr2+=kCacheLineLength*6;
			addr3+=kCacheLineLength*6;

			addr4+=kCacheLineLength*6;
		}
	};

	//.........................................................................

	void TestCopyNaive(size_t arrayLength){
		assume(arrayLength>=100);
		for(auto j=0; j<arrayLength; j++){
			b[j]=a[j];
		}
	};

	void TestCopyNaive2(size_t arrayLength){
		assume(arrayLength>=100);
		for(auto j=0; j<arrayLength; j+=2){
			b[j+0]=a[j+0];
			b[j+1]=a[j+1];
		}
	};

	void TestCopySTL(size_t arrayLength){
		std::copy( a.begin(), a.begin()+arrayLength, b.begin() );

	}

	void TestCopyC(size_t arrayLength){
		memcpy(&b[0], &a[0], arrayLength*sizeof(a[0]) );
	}

#if 1
	void TestAntiCopyDCZVA(size_t arrayLength){
		STREAM_TYPE sum0=0, sum1=1, sum2=2, sum3=3;

		const size_t kCacheLineLength=64,
		  kNumLines4=(arrayLength*sizeof(STREAM_TYPE)/kCacheLineLength)/4;
		const auto kOffset=kCacheLineLength*200;
		auto  addr=a.begin()+kOffset;
		byte* addr0=reinterpret_cast<byte*>(addr),
		      *addr1=addr0+kCacheLineLength,
		      *addr2=addr1+kCacheLineLength,
		      *addr3=addr2+kCacheLineLength;
		byte* addr0x=addr0-kOffset,
			*addr1x=addr1-kOffset,
			*addr2x=addr2-kOffset,
			*addr3x=addr3-kOffset;
		for(auto j=0; j<kNumLines4; j++){
			asm volatile(
			"dc zva, %0\n\t"
			"dc zva, %1\n\t"
			"dc zva, %2\n\t"
			"dc zva, %3\n\t"
			"ldp q0, q1, [%4, #256]!\n\t"
			"ldp q0, q1, [%5, #256]!\n\t"
			"ldp q0, q1, [%6, #256]!\n\t"
			"ldp q0, q1, [%7, #256]!\n\t"
			::"r" (addr0), "r" (addr1), "r" (addr2), "r" (addr3),
			  "r" (addr0x), "r" (addr1x), "r" (addr2x), "r" (addr3x)
			);
/*
			sum0+=*reinterpret_cast<STREAM_TYPE*>(addr0);
			sum1+=*reinterpret_cast<STREAM_TYPE*>(addr1);
			sum2+=*reinterpret_cast<STREAM_TYPE*>(addr2);
			sum3+=*reinterpret_cast<STREAM_TYPE*>(addr3);

			sum0+=*reinterpret_cast<STREAM_TYPE*>(addr0-kOffset);
			sum1+=*reinterpret_cast<STREAM_TYPE*>(addr1-kOffset);
			sum2+=*reinterpret_cast<STREAM_TYPE*>(addr2-kOffset);
			sum3+=*reinterpret_cast<STREAM_TYPE*>(addr3-kOffset);
*/

			addr0+=kCacheLineLength*4;
			addr1+=kCacheLineLength*4;
			addr2+=kCacheLineLength*4;
			addr3+=kCacheLineLength*4;
		}
		NO_OPTIMIZE(sum0+sum1+sum2+sum3==1);
	};
#endif
/*
	void TestAntiCopyDCZVA(size_t arrayLength){
		STREAM_TYPE sum0=0, sum1=0, sum2=0, sum3=0;
		auto  addr=a.begin();
//		byte* addr0=reinterpret_cast<byte*>(addr),
		auto arrayLength4=arrayLength/4;
		assume(arrayLength>=100);
		for(auto j=0; j<arrayLength4; j++){
			asm volatile(
			"stp %0, %0, [%0, #64]\n\t"
			"stp %0, %0, [%0, #96]\n\t"
			::"r" (addr)
			);
			sum0+=*addr++;
			sum1+=*addr++;
			sum2+=*addr++;
			sum3+=*addr++;
		}
		NO_OPTIMIZE(sum0+sum1+sum2+sum3==1);
	};
*/

	//.........................................................................

	void TestMoveC8(size_t arrayLength){
//auto a0=&a[0], a1=&a[1];
		memmove(&a[0], &a[1], (arrayLength-1)*sizeof(a[0]) );
	}
	void TestMoveC16(size_t arrayLength){
		memmove(&a[0], &a[2], (arrayLength-2)*sizeof(a[0]) );
	}
	void TestMoveC32(size_t arrayLength){
		memmove(&a[0], &a[4], (arrayLength-4)*sizeof(a[0]) );
	}
	void TestMoveC64(size_t arrayLength){
		memmove(&a[0], &a[8], (arrayLength-8)*sizeof(a[0]) );
	}
	void TestMoveC128(size_t arrayLength){
		memmove(&a[0], &a[16], (arrayLength-16)*sizeof(a[0]) );
	}
	void TestMoveC256(size_t arrayLength){
		memmove(&a[0], &a[32], (arrayLength-32)*sizeof(a[0]) );
	}
	//.........................................................................

	void TestFlip(size_t arrayLength){
		STREAM_TYPE t0, t1, t2, t3, t4, t5, t6, t7;
		assume(arrayLength>=100);
		for(auto j=0; j<arrayLength; j+=8){
			t0=a[j+0];
			t1=a[j+1];
			t2=a[j+2];
			t3=a[j+3];
			t4=a[j+4];
			t5=a[j+5];
			t6=a[j+6];
			t7=a[j+7];

			a[j+0]=t7;
			a[j+1]=t6;
			a[j+2]=t5;
			a[j+3]=t4;
			a[j+4]=t3;
			a[j+5]=t2;
			a[j+6]=t1;
			a[j+7]=t0;
		}
	};

	void TestFlipV(size_t arrayLength){
		STREAM_TYPE t0, t1, t2, t3, t4, t5, t6, t7;
		assume(arrayLength>=100);
		for(auto j=0; j<arrayLength; j+=8){
			t0=a[j+0];
			t1=a[j+1];
			t2=a[j+2];
			t3=a[j+3];
			t4=a[j+4];
			t5=a[j+5];
			t6=a[j+6];
			t7=a[j+7];

			a[j+0]=t6;
			a[j+1]=t7;
			a[j+2]=t4;
			a[j+3]=t5;
			a[j+4]=t2;
			a[j+5]=t3;
			a[j+6]=t0;
			a[j+7]=t1;
		}
	};

	void TestFlipV2(size_t arrayLength){
		STREAM_TYPE t0, t1, t2, t3, t4, t5, t6, t7;
		auto a=&this->a[0];
		auto b=&a[arrayLength-8];

		assume(arrayLength>=100);
		auto numIterations=arrayLength/8;
		//是的，这会留下少数几次（<8）迭代未处理
		// 顺其自然吧（c'est la vie）。

		for(auto j=0; j<numIterations; j++){
			t0=a[0];
			t1=a[1];
			t2=a[2];
			t3=a[3];
			t4=a[4];
			t5=a[5];
			t6=a[6];
			t7=a[7]; a+=8;

			b[0]=t6;
			b[1]=t7;
			b[2]=t4;
			b[3]=t5;
			b[4]=t2;
			b[5]=t3;
			b[6]=t0;
			b[7]=t1; b-=8;
		}
	};

	void TestFlipVAsm(size_t arrayLength){
		auto arrayLength8=arrayLength/8;
		auto addr=a.begin();
		auto addr0=reinterpret_cast<STREAM_TYPE*>(addr),
			 addr1=addr0+2,
			 addr2=addr0+4,
			 addr3=addr0+6;
		for(auto j=0; j<arrayLength8; j++){
			asm volatile(
			"ldp q0, q1, [%0] \n\t"
			"ldp q2, q3, [%2] \n\t"

			"str x10, [%3] \n\t"
			"str x10, [%0] \n\t"
			"str x10, [%2] \n\t"
			"str x10, [%1] \n\t"
			::"r" (addr0), "r" (addr1), "r" (addr2), "r" (addr3)
			);
			addr0+=8;
			addr1+=8;
			addr2+=8;
			addr3+=8;
		}
	};

	//.........................................................................
#define k3 1
#define k4 1

	void TestAdd(size_t arrayLength){
		assume(arrayLength>=100);
		for(auto j=0; j<arrayLength/k3; j++){
			c[j]=a[j]+b[j];
		}
	};
	void TestAddOverwrite(size_t arrayLength){
		assume(arrayLength>=100);
		for(auto j=0; j<arrayLength/k3; j++){
			a[j]=a[j]+b[j];
		}
	};

	//这并非真正的 MAC！我想要一种具有 MAC 结构的操作，
	// 但不带浮点 FMAC 的延迟复杂性，也不带
	// 整数 FMAC 的 128 位乘法复杂性。
	void TestFMAC(size_t arrayLength){
		assume(arrayLength>=100);
		for(auto j=0; j<arrayLength/k4; j++){
			d[j]=a[j]+b[j]|c[j];
		}
	};
	void TestFMACOverwrite(size_t arrayLength){
		assume(arrayLength>=100);
		for(auto j=0; j<arrayLength/k4; j++){
			a[j]=a[j]+b[j]|c[j];
		}
	};

	//.........................................................................
	struct TestData{
		testMemberFn 						fn;
		string								name;
		double								numLdStOps;
	};
	struct TestDataBlock{
		TestData* 		tests;
		int       		numTests;

		testMemberFn	preflightFn;

		array<int,VARIABLE_COUNTERS_COUNT>
		          		counterSettings;
		array<int,VARIABLE_COUNTERS_COUNT+1>
						printOrdering;
		array<string,VARIABLE_COUNTERS_COUNT>
						printStrings;
	};
	
	static TestData testsLSULd[], testsLSUSt[], testsLSUStLd[],
					testsLoad[], testsStore[],
					testsCopy[], testsOps[];
	static TestDataBlock  testDataBlocks[];
	static TestDataBlock  testLSUDataBlocks[];
};

PerformBandwidthStruct::TestData PerformBandwidthStruct::testsLSULd[]={
	{&PerformBandwidthStruct::TestLD_B<0>, "LSU LoadB 0", 1},
	{&PerformBandwidthStruct::TestLD_B<1>, "LSU LoadB 1", 1},
	{&PerformBandwidthStruct::TestLD_B<2>, "LSU LoadB 2", 1},
	{&PerformBandwidthStruct::TestLD_B<4>, "LSU LoadB 4", 1},
	{&PerformBandwidthStruct::TestLD_B<8>, "LSU LoadB 8", 1},
	{&PerformBandwidthStruct::TestLD_B<16>, "LSU LoadB 16", 1},
	{&PerformBandwidthStruct::TestLD_B<32>, "LSU LoadB 32", 1},
	{&PerformBandwidthStruct::TestLD_B<64>, "LSU LoadB 64", 1},
	{&PerformBandwidthStruct::TestLD_B<128>, "LSU LoadB 128", 1},
	{&PerformBandwidthStruct::TestLD_B<128+16>, "LSU LoadB 128+16", 1},
	{&PerformBandwidthStruct::TestLD_B<128+32>, "LSU LoadB 128+32", 1},
	{&PerformBandwidthStruct::TestLD_B<128+48>, "LSU LoadB 128+48", 1},
	{&PerformBandwidthStruct::TestLD_B<256>, "LSU LoadB 256", 1},
	{&PerformBandwidthStruct::TestLD_B<256+16>, "LSU LoadB 256+16", 1},
	{&PerformBandwidthStruct::TestLD_B<256+32>, "LSU LoadB 256+32", 1},
	{&PerformBandwidthStruct::TestLD_B<256+48>, "LSU LoadB 256+48", 1},

	{&PerformBandwidthStruct::TestLD_H<0>, "LSU LoadH 0", 1},
	{&PerformBandwidthStruct::TestLD_H<1>, "LSU LoadH 1", 1},
	{&PerformBandwidthStruct::TestLD_H<2>, "LSU LoadH 2", 1},
	{&PerformBandwidthStruct::TestLD_H<4>, "LSU LoadH 4", 1},
	{&PerformBandwidthStruct::TestLD_H<8>, "LSU LoadH 8", 1},
	{&PerformBandwidthStruct::TestLD_H<16>, "LSU LoadH 16", 1},
	{&PerformBandwidthStruct::TestLD_H<32>, "LSU LoadH 32", 1},
	{&PerformBandwidthStruct::TestLD_H<64>, "LSU LoadH 64", 1},
	{&PerformBandwidthStruct::TestLD_H<128>, "LSU LoadH 128", 1},
	{&PerformBandwidthStruct::TestLD_H<256>, "LSU LoadH 256", 1},

	{&PerformBandwidthStruct::TestLD_W<0>, "LSU LoadW 0", 1},
	{&PerformBandwidthStruct::TestLD_W<1>, "LSU LoadW 1", 1},
	{&PerformBandwidthStruct::TestLD_W<2>, "LSU LoadW 2", 1},
	{&PerformBandwidthStruct::TestLD_W<4>, "LSU LoadW 4", 1},
	{&PerformBandwidthStruct::TestLD_W<8>, "LSU LoadW 8", 1},
	{&PerformBandwidthStruct::TestLD_W<16>, "LSU LoadW 16", 1},
	{&PerformBandwidthStruct::TestLD_W<32>, "LSU LoadW 32", 1},
	{&PerformBandwidthStruct::TestLD_W<64>, "LSU LoadW 64", 1},
	{&PerformBandwidthStruct::TestLD_W<128>, "LSU LoadW 128", 1},
	{&PerformBandwidthStruct::TestLD_W<256>, "LSU LoadW 256", 1},

	{&PerformBandwidthStruct::TestLD_X<0>, "LSU LoadX 0", 1},
	{&PerformBandwidthStruct::TestLD_X<1>, "LSU LoadX 1", 1},
	{&PerformBandwidthStruct::TestLD_X<2>, "LSU LoadX 2", 1},
	{&PerformBandwidthStruct::TestLD_X<4>, "LSU LoadX 4", 1},
	{&PerformBandwidthStruct::TestLD_X<8>, "LSU LoadX 8", 1},
	{&PerformBandwidthStruct::TestLD_X<16>, "LSU LoadX 16", 1},
	{&PerformBandwidthStruct::TestLD_X<32>, "LSU LoadX 32", 1},
	{&PerformBandwidthStruct::TestLD_X<64>, "LSU LoadX 64", 1},
	{&PerformBandwidthStruct::TestLD_X<128>, "LSU LoadX 128", 1},
	{&PerformBandwidthStruct::TestLD_X<256>, "LSU LoadX 256", 1},

	{&PerformBandwidthStruct::TestLD_Q<0>, "LSU LoadQ 0", 1},
	{&PerformBandwidthStruct::TestLD_Q<1>, "LSU LoadQ 1", 1},
	{&PerformBandwidthStruct::TestLD_Q<2>, "LSU LoadQ 2", 1},
	{&PerformBandwidthStruct::TestLD_Q<4>, "LSU LoadQ 4", 1},
	{&PerformBandwidthStruct::TestLD_Q<8>, "LSU LoadQ 8", 1},
	{&PerformBandwidthStruct::TestLD_Q<16>, "LSU LoadQ 16", 1},
	{&PerformBandwidthStruct::TestLD_Q<32>, "LSU LoadQ 32", 1},
	{&PerformBandwidthStruct::TestLD_Q<64>, "LSU LoadQ 64", 1},
	{&PerformBandwidthStruct::TestLD_Q<128>, "LSU LoadQ 128", 1},
	{&PerformBandwidthStruct::TestLD_Q<256>, "LSU LoadQ 256", 1},
	{&PerformBandwidthStruct::TestLD_Q<512>, "LSU LoadQ 512", 1},
	{&PerformBandwidthStruct::TestLD_Q<1024>, "LSU LoadQ 1024", 1},

#if ALLOW_ASM
	{&PerformBandwidthStruct::TestLD_P<32>, "LSU LoadP 0", 1},
/*	{&PerformBandwidthStruct::TestLD_P<1>, "LSU LoadP 1", 1},
	{&PerformBandwidthStruct::TestLD_P<2>, "LSU LoadP 2", 1},
	{&PerformBandwidthStruct::TestLD_P<4>, "LSU LoadP 4", 1},*/
	{&PerformBandwidthStruct::TestLD_P<8>, "LSU LoadP 8", 1},
	{&PerformBandwidthStruct::TestLD_P<16>, "LSU LoadP 16", 1},
	{&PerformBandwidthStruct::TestLD_P<32>, "LSU LoadP 32", 1},
	{&PerformBandwidthStruct::TestLD_P<64>, "LSU LoadP 64", 1},
	{&PerformBandwidthStruct::TestLD_P<128>, "LSU LoadP 128", 1},
	{&PerformBandwidthStruct::TestLD_P<256>, "LSU LoadP 256", 1},
#endif //ALLOW_ASM

	{&PerformBandwidthStruct::TestLD_PQ<0>, "LSU LoadPQ 0", 1},
/*	{&PerformBandwidthStruct::TestLD_PQ<1>, "LSU LoadPQ 1", 1},
	{&PerformBandwidthStruct::TestLD_PQ<2>, "LSU LoadPQ 2", 1},
	{&PerformBandwidthStruct::TestLD_PQ<4>, "LSU LoadPQ 4", 1},
	{&PerformBandwidthStruct::TestLD_PQ<8>, "LSU LoadPQ 8", 1},*/
	{&PerformBandwidthStruct::TestLD_PQ<16>, "LSU LoadPQ 16", 1},
	{&PerformBandwidthStruct::TestLD_PQ<32>, "LSU LoadPQ 32", 1},
	{&PerformBandwidthStruct::TestLD_PQ<64>, "LSU LoadPQ 64", 1},
	{&PerformBandwidthStruct::TestLD_PQ<128>, "LSU LoadPQ 128", 1},
	{&PerformBandwidthStruct::TestLD_PQ<256>, "LSU LoadPQ 256", 1},

	{&PerformBandwidthStruct::TestLD_X1<0>, "LSU LoadX1 0", 1},
	{&PerformBandwidthStruct::TestLD_X1<1>, "LSU LoadX1 1", 1},
	{&PerformBandwidthStruct::TestLD_X1<2>, "LSU LoadX1 2", 1},
	{&PerformBandwidthStruct::TestLD_X1<4>, "LSU LoadX1 4", 1},
	{&PerformBandwidthStruct::TestLD_X1<8>, "LSU LoadX1 8", 1},
	{&PerformBandwidthStruct::TestLD_X1<16>, "LSU LoadX1 16", 1},
	{&PerformBandwidthStruct::TestLD_X1<32>, "LSU LoadX1 32", 1},
	{&PerformBandwidthStruct::TestLD_X1<64>, "LSU LoadX1 64", 1},
	{&PerformBandwidthStruct::TestLD_X1<128>, "LSU LoadX1 128", 1},
	{&PerformBandwidthStruct::TestLD_X1<256>, "LSU LoadX1 256", 1},

	{&PerformBandwidthStruct::TestLD_Q1<0>, "LSU LoadQ1 0", 1},
	{&PerformBandwidthStruct::TestLD_Q1<1>, "LSU LoadQ1 1", 1},
	{&PerformBandwidthStruct::TestLD_Q1<2>, "LSU LoadQ1 2", 1},
	{&PerformBandwidthStruct::TestLD_Q1<4>, "LSU LoadQ1 4", 1},
	{&PerformBandwidthStruct::TestLD_Q1<8>, "LSU LoadQ1 8", 1},
	{&PerformBandwidthStruct::TestLD_Q1<16>, "LSU LoadQ1 16", 1},
	{&PerformBandwidthStruct::TestLD_Q1<32>, "LSU LoadQ1 32", 1},
	{&PerformBandwidthStruct::TestLD_Q1<64>, "LSU LoadQ1 64", 1},
	{&PerformBandwidthStruct::TestLD_Q1<128>, "LSU LoadQ1 128", 1},
	{&PerformBandwidthStruct::TestLD_Q1<256>, "LSU LoadQ1 256", 1},

	{&PerformBandwidthStruct::TestLD_PQ1<0>, "LSU LoadPQ1 0", 1},
/*	{&PerformBandwidthStruct::TestLD_PQ1<1>, "LSU LoadPQ1 1", 1},
	{&PerformBandwidthStruct::TestLD_PQ1<2>, "LSU LoadPQ1 2", 1},
	{&PerformBandwidthStruct::TestLD_PQ1<4>, "LSU LoadPQ1 4", 1},
	{&PerformBandwidthStruct::TestLD_PQ1<8>, "LSU LoadPQ1 8", 1},*/
	{&PerformBandwidthStruct::TestLD_PQ1<16>, "LSU LoadPQ1 16", 1},
	{&PerformBandwidthStruct::TestLD_PQ1<32>, "LSU LoadPQ1 32", 1},
	{&PerformBandwidthStruct::TestLD_PQ1<64>, "LSU LoadPQ1 64", 1},
	{&PerformBandwidthStruct::TestLD_PQ1<128>, "LSU LoadPQ1 128", 1},
	{&PerformBandwidthStruct::TestLD_PQ1<256>, "LSU LoadPQ1 256", 1},

	{&PerformBandwidthStruct::TestLD_QA<0>, "LSU LoadQA 0", 1},
	{&PerformBandwidthStruct::TestLD_QA<1>, "LSU LoadQA 1", 1},
	{&PerformBandwidthStruct::TestLD_QA<2>, "LSU LoadQA 2", 1},
	{&PerformBandwidthStruct::TestLD_QA<4>, "LSU LoadQA 4", 1},
	{&PerformBandwidthStruct::TestLD_QA<8>, "LSU LoadQA 8", 1},
	{&PerformBandwidthStruct::TestLD_QA<16>, "LSU LoadQA 16", 1},
	{&PerformBandwidthStruct::TestLD_QA<32>, "LSU LoadQA 32", 1},
	{&PerformBandwidthStruct::TestLD_QA<64>, "LSU LoadQA 64", 1},
	{&PerformBandwidthStruct::TestLD_QA<128>, "LSU LoadQA 128", 1},
	{&PerformBandwidthStruct::TestLD_QA<256>, "LSU LoadQA 256", 1},
	{&PerformBandwidthStruct::TestLD_QA<512>, "LSU LoadQA 512", 1},
	{&PerformBandwidthStruct::TestLD_QA<1024>, "LSU LoadQA 1024", 1},
};
//.............................................................................

PerformBandwidthStruct::TestData PerformBandwidthStruct::testsLSUSt[]={
	{&PerformBandwidthStruct::TestST_B<0>, "LSU StoreB 0", 1},
	{&PerformBandwidthStruct::TestST_B<1>, "LSU StoreB 1", 1},
	{&PerformBandwidthStruct::TestST_B<2>, "LSU StoreB 2", 1},
	{&PerformBandwidthStruct::TestST_B<4>, "LSU StoreB 4", 1},
	{&PerformBandwidthStruct::TestST_B<8>, "LSU StoreB 8", 1},
	{&PerformBandwidthStruct::TestST_B<16>, "LSU StoreB 16", 1},
	{&PerformBandwidthStruct::TestST_B<32>, "LSU StoreB 32", 1},
	{&PerformBandwidthStruct::TestST_B<64>, "LSU StoreB 64", 1},
	{&PerformBandwidthStruct::TestST_B<128>, "LSU StoreB 128", 1},
	{&PerformBandwidthStruct::TestST_B<256>, "LSU StoreB 256", 1},

	{&PerformBandwidthStruct::TestST_Q<0>, "LSU StoreQ 0", 1},
	{&PerformBandwidthStruct::TestST_Q<1>, "LSU StoreQ 1", 1},
	{&PerformBandwidthStruct::TestST_Q<2>, "LSU StoreQ 2", 1},
	{&PerformBandwidthStruct::TestST_Q<4>, "LSU StoreQ 4", 1},
	{&PerformBandwidthStruct::TestST_Q<8>, "LSU StoreQ 8", 1},
	{&PerformBandwidthStruct::TestST_Q<16>, "LSU StoreQ 16", 1},
	{&PerformBandwidthStruct::TestST_Q<32>, "LSU StoreQ 32", 1},
	{&PerformBandwidthStruct::TestST_Q<64>, "LSU StoreQ 64", 1},
	{&PerformBandwidthStruct::TestST_Q<128>, "LSU StoreQ 128", 1},
	{&PerformBandwidthStruct::TestST_Q<256>, "LSU StoreQ 256", 1},

	{&PerformBandwidthStruct::TestST_PQ<0>, "LSU StorePQ 0", 1},
/*	{&PerformBandwidthStruct::TestST_PQ<1>, "LSU StorePQ 1", 1},
	{&PerformBandwidthStruct::TestST_PQ<2>, "LSU StorePQ 2", 1},
	{&PerformBandwidthStruct::TestST_PQ<4>, "LSU StorePQ 4", 1},
	{&PerformBandwidthStruct::TestST_PQ<8>, "LSU StorePQ 8", 1},*/
	{&PerformBandwidthStruct::TestST_PQ<16>, "LSU StorePQ 16", 1},
	{&PerformBandwidthStruct::TestST_PQ<32>, "LSU StorePQ 32", 1},
	{&PerformBandwidthStruct::TestST_PQ<64>, "LSU StorePQ 64", 1},
	{&PerformBandwidthStruct::TestST_PQ<128>, "LSU StorePQ 128", 1},
	{&PerformBandwidthStruct::TestST_PQ<256>, "LSU StorePQ 256", 1},

	{&PerformBandwidthStruct::TestST_Q1<0>, "LSU StoreQ1 0", 1},
	{&PerformBandwidthStruct::TestST_Q1<1>, "LSU StoreQ1 1", 1},
	{&PerformBandwidthStruct::TestST_Q1<2>, "LSU StoreQ1 2", 1},
	{&PerformBandwidthStruct::TestST_Q1<4>, "LSU StoreQ1 4", 1},
	{&PerformBandwidthStruct::TestST_Q1<8>, "LSU StoreQ1 8", 1},
	{&PerformBandwidthStruct::TestST_Q1<16>, "LSU StoreQ1 16", 1},
	{&PerformBandwidthStruct::TestST_Q1<32>, "LSU StoreQ1 32", 1},
	{&PerformBandwidthStruct::TestST_Q1<64>, "LSU StoreQ1 64", 1},
	{&PerformBandwidthStruct::TestST_Q1<128>, "LSU StoreQ1 128", 1},
	{&PerformBandwidthStruct::TestST_Q1<256>, "LSU StoreQ1 256", 1},

	{&PerformBandwidthStruct::TestST_PQ1<0>, "LSU StorePQ1 0", 1},
/*	{&PerformBandwidthStruct::TestST_PQ1<1>, "LSU StorePQ1 1", 1},
	{&PerformBandwidthStruct::TestST_PQ1<2>, "LSU StorePQ1 2", 1},
	{&PerformBandwidthStruct::TestST_PQ1<4>, "LSU StorePQ1 4", 1},
	{&PerformBandwidthStruct::TestST_PQ1<8>, "LSU StorePQ1 8", 1},*/
	{&PerformBandwidthStruct::TestST_PQ1<16>, "LSU StorePQ1 16", 1},
	{&PerformBandwidthStruct::TestST_PQ1<32>, "LSU StorePQ1 32", 1},
	{&PerformBandwidthStruct::TestST_PQ1<64>, "LSU StorePQ1 64", 1},
	{&PerformBandwidthStruct::TestST_PQ1<128>, "LSU StorePQ1 128", 1},
	{&PerformBandwidthStruct::TestST_PQ1<256>, "LSU StorePQ1 256", 1},
};
//............................................................................

PerformBandwidthStruct::TestData PerformBandwidthStruct::testsLSUStLd[]={
	{&PerformBandwidthStruct::TestSTLD_B<0>, "LSU StoreLoadB 0", 1},
	{&PerformBandwidthStruct::TestSTLD_B<1>, "LSU StoreLoadB 1", 1},
	{&PerformBandwidthStruct::TestSTLD_B<2>, "LSU StoreLoadB 2", 1},
	{&PerformBandwidthStruct::TestSTLD_B<4>, "LSU StoreLoadB 4", 1},
	{&PerformBandwidthStruct::TestSTLD_B<8>, "LSU StoreLoadB 8", 1},
	{&PerformBandwidthStruct::TestSTLD_B<16>, "LSU StoreLoadB 16", 1},
	{&PerformBandwidthStruct::TestSTLD_B<32>, "LSU StoreLoadB 32", 1},
	{&PerformBandwidthStruct::TestSTLD_B<64>, "LSU StoreLoadB 64", 1},
	{&PerformBandwidthStruct::TestSTLD_B<128>, "LSU StoreLoadB 128", 1},
	{&PerformBandwidthStruct::TestSTLD_B<256>, "LSU StoreLoadB 256", 1},

	{&PerformBandwidthStruct::TestSTLD_Q<0>, "LSU StoreLoadQ 0", 1},
	{&PerformBandwidthStruct::TestSTLD_Q<1>, "LSU StoreLoadQ 1", 1},
	{&PerformBandwidthStruct::TestSTLD_Q<2>, "LSU StoreLoadQ 2", 1},
	{&PerformBandwidthStruct::TestSTLD_Q<4>, "LSU StoreLoadQ 4", 1},
	{&PerformBandwidthStruct::TestSTLD_Q<8>, "LSU StoreLoadQ 8", 1},
	{&PerformBandwidthStruct::TestSTLD_Q<16>, "LSU StoreLoadQ 16", 1},
	{&PerformBandwidthStruct::TestSTLD_Q<32>, "LSU StoreLoadQ 32", 1},
	{&PerformBandwidthStruct::TestSTLD_Q<64>, "LSU StoreLoadQ 64", 1},
	{&PerformBandwidthStruct::TestSTLD_Q<128>, "LSU StoreLoadQ 128", 1},
	{&PerformBandwidthStruct::TestSTLD_Q<256>, "LSU StoreLoadQ 256", 1},

	{&PerformBandwidthStruct::TestSTLD_QA<0>, "LSU StoreLoadQA 0", 1},
	{&PerformBandwidthStruct::TestSTLD_QA<1>, "LSU StoreLoadQA 1", 1},
	{&PerformBandwidthStruct::TestSTLD_QA<2>, "LSU StoreLoadQA 2", 1},
	{&PerformBandwidthStruct::TestSTLD_QA<4>, "LSU StoreLoadQA 4", 1},
	{&PerformBandwidthStruct::TestSTLD_QA<8>, "LSU StoreLoadQA 8", 1},
	{&PerformBandwidthStruct::TestSTLD_QA<16>, "LSU StoreLoadQA 16", 1},
	{&PerformBandwidthStruct::TestSTLD_QA<32>, "LSU StoreLoadQA 32", 1},
	{&PerformBandwidthStruct::TestSTLD_QA<64>, "LSU StoreLoadQA 64", 1},
	{&PerformBandwidthStruct::TestSTLD_QA<128>, "LSU StoreLoadQA 128", 1},
	{&PerformBandwidthStruct::TestSTLD_QA<256>, "LSU StoreLoadQA 256", 1},

	{&PerformBandwidthStruct::TestSTLD_QB<0>, "LSU StoreLoadQB 0", 1},
	{&PerformBandwidthStruct::TestSTLD_QB<1>, "LSU StoreLoadQB 1", 1},
	{&PerformBandwidthStruct::TestSTLD_QB<2>, "LSU StoreLoadQB 2", 1},
	{&PerformBandwidthStruct::TestSTLD_QB<4>, "LSU StoreLoadQB 4", 1},
	{&PerformBandwidthStruct::TestSTLD_QB<8>, "LSU StoreLoadQB 8", 1},
	{&PerformBandwidthStruct::TestSTLD_QB<16>, "LSU StoreLoadQB 16", 1},
	{&PerformBandwidthStruct::TestSTLD_QB<32>, "LSU StoreLoadQB 32", 1},
	{&PerformBandwidthStruct::TestSTLD_QB<64>, "LSU StoreLoadQB 64", 1},
	{&PerformBandwidthStruct::TestSTLD_QB<128>, "LSU StoreLoadQB 128", 1},
	{&PerformBandwidthStruct::TestSTLD_QB<256>, "LSU StoreLoadQB 256", 1},

	{&PerformBandwidthStruct::TestST1LD3_B<0>, "LSU Store1Load3B 0", 1},
	{&PerformBandwidthStruct::TestST1LD3_B<1>, "LSU Store1Load3B 1", 1},
	{&PerformBandwidthStruct::TestST1LD3_B<2>, "LSU Store1Load3B 2", 1},
	{&PerformBandwidthStruct::TestST1LD3_B<4>, "LSU Store1Load3B 4", 1},
	{&PerformBandwidthStruct::TestST1LD3_B<8>, "LSU Store1Load3B 8", 1},
	{&PerformBandwidthStruct::TestST1LD3_B<16>, "LSU Store1Load3B 16", 1},
	{&PerformBandwidthStruct::TestST1LD3_B<32>, "LSU Store1Load3B 32", 1},
	{&PerformBandwidthStruct::TestST1LD3_B<64>, "LSU Store1Load3B 64", 1},
	{&PerformBandwidthStruct::TestST1LD3_B<128>, "LSU Store1Load3B 128", 1},
	{&PerformBandwidthStruct::TestST1LD3_B<256>, "LSU Store1Load3B 256", 1},
	{&PerformBandwidthStruct::TestST1LD3_B<320>, "LSU Store1Load3B 320", 1},
};
//............................................................................

PerformBandwidthStruct::TestData PerformBandwidthStruct::testsLoad[]={
	{&PerformBandwidthStruct::TestReduceNaive, "Naive Reduction", 1},
	{&PerformBandwidthStruct::TestReduceSTL, "STL Reduction", 1},
	{&PerformBandwidthStruct::TestReduce8Wide, "Reduction 8Wide", 1},

	{&PerformBandwidthStruct::TestLDP, "Reduction LDP", 1},
	{&PerformBandwidthStruct::TestLDNP, "Reduction LDNP", 1},
	{&PerformBandwidthStruct::TestLDPQ, "Reduction LDPQ", 1},
	{&PerformBandwidthStruct::TestLDNPQ, "Reduction LDNPQ", 1},
	{&::PerformBandwidthStruct::TestReducAntiNaive, "AntiNaive Reduction", 1},

	{&PerformBandwidthStruct::TestReduce2, "Reduction 2 arrays", 1},
	{&PerformBandwidthStruct::TestReduce3, "Reduction 3 arrays", 1},
	{&PerformBandwidthStruct::TestReduce4, "Reduction 4 arrays", 1},
};

PerformBandwidthStruct::TestData PerformBandwidthStruct::testsStore[]={
	{&PerformBandwidthStruct::TestFill, "Naive Fill", 1},
	{&PerformBandwidthStruct::TestFill2, "Naive Fill2", 1},
	{&PerformBandwidthStruct::TestFill3, "Naive Fill Partial", .75},
	{&PerformBandwidthStruct::TestFillSTL,"STL Fill", 1},

	{&PerformBandwidthStruct::TestSTP, "STP", 1},
	{&PerformBandwidthStruct::TestSTNP, "STNP", 1},
	{&PerformBandwidthStruct::TestSTPQ, "STPQ", 1},
	{&PerformBandwidthStruct::TestSTNPQ, "STNPQ", 1},

	{&PerformBandwidthStruct::TestDCZero,"DC ZVA", 1},
	{&PerformBandwidthStruct::TestDCZeroWithLoad,"DC ZVA with load", 1},
	{&PerformBandwidthStruct::TestDCZeroWithStore,"DC ZVA with store", 1},
	{&PerformBandwidthStruct::TestDCZeroWithStoreAsm,"DC ZVA with store asm", 1},
};

PerformBandwidthStruct::TestData PerformBandwidthStruct::testsCopy[]={
	{&PerformBandwidthStruct::TestFlip, "Flip CL (permute)", 2},
	{&PerformBandwidthStruct::TestFlipV, "Flip CL (no permute)", 2},
	{&PerformBandwidthStruct::TestFlipVAsm, "Flip CL (no permute) asm", 2},
	{&PerformBandwidthStruct::TestFlipV2, "Flip Address range (no permute)", 2},

	{&PerformBandwidthStruct::TestCopyNaive, "Naive Copy", 2},
	{&PerformBandwidthStruct::TestCopyNaive2, "Naive Copy2", 2},
	{&PerformBandwidthStruct::TestCopyC, "C Copy", 2},
	{&PerformBandwidthStruct::TestCopySTL, "STL Copy", 2},
	{&PerformBandwidthStruct::TestAntiCopyDCZVA,"AntiCopy DC ZVA", 1.5},
//	{&PerformBandwidthStruct::TestAntiCopyDCZVA,"AntiCopy DC ZVA", 2},

	{&PerformBandwidthStruct::TestMoveC8, "C memmove8", 2},
	{&PerformBandwidthStruct::TestMoveC16, "C memmove16", 2},
	{&PerformBandwidthStruct::TestMoveC32, "C memmove32", 2},
	{&PerformBandwidthStruct::TestMoveC64, "C memmove64", 2},
	{&PerformBandwidthStruct::TestMoveC128, "C memmove128", 2},
	{&PerformBandwidthStruct::TestMoveC256, "C memmove256", 2},
};

PerformBandwidthStruct::TestData PerformBandwidthStruct::testsOps[]={
	{&PerformBandwidthStruct::TestAdd, "Add Op", -3},
	{&PerformBandwidthStruct::TestAddOverwrite, "Add Overwrite", -3},
	{&PerformBandwidthStruct::TestFMAC, "FMAC Op", -4},
	{&PerformBandwidthStruct::TestFMACOverwrite, "FMAC Overwrite", -4},
};

/*
//来自 /usr/share/kpep/a14.plist
#define MAP_LDST_UOP 		125		//
#define LD_UNIT_UOP			166		//
#define INST_LDST			155		//5
#define L1D_CACHE_MISS_LD	163
#define LD_NT_UOP			230

#define ST_UNIT_UOP			167
#define L1D_CACHE_MISS_ST	162
#define L1D_CACHE_WRITEBACK 168
#define ST_NT_UOP			229
#define ST_MEMORY_ORDER_VIOLATION_NONSPEC 196 //5,4,3
*/

#define makeTDB(tests)					\
	static_cast<TestData*>(tests), lengthof(tests)

PerformBandwidthStruct::TestDataBlock
  PerformBandwidthStruct::testLSUDataBlocks[]={

	{makeTDB(PerformBandwidthStruct::testsLSULd), nullptr,
	  {MAP_LDST_UOP, LD_UNIT_UOP, L1D_CACHE_MISS_LD, 0,
	  0, INST_LDST, 0, 0},
	  {0, 5, 1, 2, -1, -1,-1,-1,-1},
	  {"regs", "rets", "uops", "l1Ms", "uopNT", "","",""},
	},

	{makeTDB(PerformBandwidthStruct::testsLSUSt), nullptr,
	  {MAP_LDST_UOP, ST_UNIT_UOP, L1D_CACHE_MISS_ST, ST_NT_UOP,
	  ST_MEMORY_ORDER_VIOLATION_NONSPEC, INST_LDST, L1D_CACHE_WRITEBACK, 0},
	  {0, 5, 1, 2, 6, 3, 4, -1,-1},
	  {"regs", "rets", "uops", "l1Ms", "l1Wbs", "uopNT", "lsViol",""},
	},

	{makeTDB(PerformBandwidthStruct::testsLSUStLd), nullptr,
	  {MAP_LDST_UOP, LD_UNIT_UOP, ST_UNIT_UOP, 0,
	  ST_MEMORY_ORDER_VIOLATION_NONSPEC, INST_LDST, 0, 0},
	  {0, 5, 1, 2, 4, -1,-1,-1,-1},
	  {"regs", "rets", "uopsL", "uopsS", "lsViol", "","",""},
	},

};

PerformBandwidthStruct::TestDataBlock
  PerformBandwidthStruct::testDataBlocks[]={

	{makeTDB(PerformBandwidthStruct::testsLoad), nullptr,
	  {MAP_LDST_UOP, LD_UNIT_UOP, L1D_CACHE_MISS_LD, LD_NT_UOP,
	  0, INST_LDST, 0, 0},
	  {0, 5, 1, 2, 3, -1,-1,-1,-1},
	  {"regs", "rets", "uops", "l1Ms", "uopNT", "","",""},
	},

	{makeTDB(PerformBandwidthStruct::testsStore), &PerformBandwidthStruct::PreflightLDPQ,
	  {MAP_LDST_UOP, ST_UNIT_UOP, L1D_CACHE_MISS_ST, ST_NT_UOP,
	  ST_MEMORY_ORDER_VIOLATION_NONSPEC, INST_LDST, L1D_CACHE_WRITEBACK, 0},
	  {0, 5, 1, 2, 6, 3, 4, -1,-1},
	  {"regs", "rets", "uops", "l1Ms", "l1WB", "uopNT", "lsViol",""},
	},

	{makeTDB(PerformBandwidthStruct::testsCopy), nullptr,
//	  {MAP_LDST_UOP, ST_UNIT_UOP, L1D_CACHE_MISS_ST, LD_NT_UOP,
	  {MAP_LDST_UOP, ST_UNIT_UOP, L1D_CACHE_MISS_ST, ST_NT_UOP,
	  LD_UNIT_UOP, INST_LDST, L1D_CACHE_WRITEBACK, L1D_CACHE_MISS_LD},
	  {0, 5, 1, 2, 6, 3, 4, 7,-1},
	  {"regs", "rets", "uopSt", "l1Ms", "l1WB", "uopNT", "uopLd","l1Ms"},
	},

	{makeTDB(PerformBandwidthStruct::testsOps), nullptr,
	  {0,0,0,0,0,0,0,0}, {-1,-1,-1,-1,-1,-1,-1,-1,-1},
	  {"","","","","","","",""},
	},

};

//=============================================================================

//该 tuple 元素含义如下：
// <0> 区域长度，单位为 STREAM_TYPE（即 UINT64 的个数）
// <1> 每次操作的缩放因子（load+store 次数）
// <2> 耗时（单位：ns）
// <3> 性能计数器数组值（原始值，未按 load/store 次数缩放）
struct BWLengthCyclesVector{
	vector< tuple<size_t, double, counters_t> > v;
	double  											scale;
	PerformBandwidthStruct::TestDataBlock& 				tdb;

	BWLengthCyclesVector(LengthsVector& lv, CyclesVectorB& cv, double scale,
	    PerformBandwidthStruct::TestDataBlock& tdb):
	    scale(scale), tdb(tdb){
		v.reserve( lv.size() );
		for(auto i=0; i<lv.size(); i++){
			v.push_back( tuple(
			  lv[i], cv[i].second, cv[i].first ));
		}
	}
};

inline std::ostream& operator<<(std::ostream& os, BWLengthCyclesVector const& lcv){
	auto lcvv=lcv.v;
	for(auto i=0; i<lcvv.size(); i++){
		auto scale     =lcv.scale;
		if(scale<0){scale=1;}
		auto& counters =get<2>(lcvv[i]);
		auto cycles    =counters[0+0];

		auto length   =get<0>(lcvv[i]);
		auto lengthInB=length*sizeof(STREAM_TYPE);
		auto scaledCycles=cycles/scale;
		auto ns       =get<1>(lcvv[i]);

		os<<fixed<<setprecision(0)<<setw(10)
			<<length
		  <<setw(10)
		  	<<lengthInB
		  <<setw(8)<<setprecision(2)
		  	<<length/scaledCycles
		  <<setw(8)<<setprecision(2)
		  	<<lengthInB/scaledCycles
		  <<setw(8)<<setprecision(2)
		  	<<lengthInB*scale/ns
		  <<setw(8)<<setprecision(2)
			<<cycles/ns;

		auto p=&lcv.tdb.printOrdering[0];
		auto idx=*p;
		while( (idx=*p++) >=0){
			os<<setw(8)<<	counters[2+idx]/length;
		}
		os<<std::endl;
/*
		auto regsLdSt  =counters[2+0];
		auto opsLd     =counters[2+1];
		auto l1MissLd  =counters[2+2];
//		auto ldNT      =counters[2+3];
		auto retLdSt   =counters[2+5];
		
		auto opsSt	   =counters[2+4];
		auto l1MissSt  =counters[2+6];
		auto l1WBSt    =counters[2+7];
		
		auto ldstViolation=counters[2+3];




<<setw(8)
<<regsLdSt/length
<<setw(8)
<<retLdSt/length
<<setw(8)
<<opsLd/length
<<setw(8)
<<l1MissLd/length
//<<setw(8)
//<<ldNT/length
<<setw(8)
<<opsSt/length
<<setw(8)
<<l1MissSt/length
<<setw(8)
<<l1WBSt/length
<<setw(8)
<<ldstViolation
		  <<std::endl;;
*/
		}
	return os<<std::endl;
}
//=============================================================================

static void PerformBandwidthProbeLSU(void){
	PerformBandwidthStruct* pbs=new PerformBandwidthStruct();
	pbs->arrayLengths.clear();
	auto arrayLength=kLSULoopCount*16*8;
	pbs->arrayLengths.push_back(arrayLength);

//遍历各个测试块
	for(auto& tdb:PerformBandwidthStruct::testLSUDataBlocks){
		setup_performance_counters(kUsePCore, &tdb.counterSettings[0]);

//遍历测试块内的各个测试
		for(auto iTest=0; iTest<tdb.numTests; iTest++){
			CyclesVectorB cycles;
			auto&         testData=tdb.tests[iTest];

//遍历外层循环计数（取平均值）以及
//          内层循环计数（均摊 perfmon 开销）
			CycleAverager cycleAverager;
//			auto scale=testData.numLdStOps;
//			if(scale<0){scale=1;}
			cycles.push_back( cycleAverager([=](){
					std::invoke(testData.fn, pbs, arrayLength);
			}, kCaptureAllCounters));

			cout<<testData.name<<endl;
			BWLengthCyclesVector lcv(pbs->arrayLengths, cycles,
			  testData.numLdStOps, tdb);
			cout<<lcv;
		}
	}
	delete pbs;
};

static void PerformBandwidthProbeToDRAM(bool fZeros){
	PerformBandwidthStruct* pbs=new PerformBandwidthStruct(fZeros);

//遍历各个测试块
	for(auto& tdb:PerformBandwidthStruct::testDataBlocks){
		setup_performance_counters(kUsePCore, &tdb.counterSettings[0]);

//遍历测试块内的各个测试
		for(auto iTest=0; iTest<tdb.numTests; iTest++){
			CyclesVectorB cycles;
			auto&         testData=tdb.tests[iTest];

			//在运行每项测试前先执行一个“清理（cleaner）”函数。
			//这用于 store 测试，通过在每次 store 测试前运行一长串 load 操作
			// 来“唤醒机器”。
			//这能让 store 的测试结果“略微”更加稳定。
			if(tdb.preflightFn)
				std::invoke(tdb.preflightFn, pbs, NULL);


//遍历各个数组长度
			for(auto iLength=0; iLength<pbs->arrayLengths.size(); iLength++){
				auto arrayLength=pbs->arrayLengths[iLength];
				auto ic         =pbs->innerCount[iLength];

//遍历外层循环计数（取平均值）以及
//          内层循环计数（均摊 perfmon 开销）
				CycleAverager cycleAverager(ic);
				auto scale=testData.numLdStOps;
				if(scale>0){scale=1;}else{scale=-scale;}
				cycles.push_back( cycleAverager([=](){
						std::invoke(testData.fn, pbs, arrayLength/scale);
				}, kCaptureAllCounters));
			}
			cout<<testData.name<<endl;
			BWLengthCyclesVector lcv(pbs->arrayLengths, cycles,
			  testData.numLdStOps, tdb);
			cout<<lcv;
		}
	}
	delete pbs;
};

void PerformBandwidthProbe(){
	auto const
	  hLine="----------------------------------------------------------------";
	cout<<"Bandwidth Tests"<<endl;
	cout<<fixed
	    <<setw(10)<<"length"<<setw(10)<<"in bytes"
	    <<setw(8)<<"op/cyc"<<setw( 8)<<"B/cyc"
	    <<setw(8)<<"GB/sec"<<setw(8)<<"GHz"<<endl;
/*
	cout<<hLine<<endl
	  <<"LSU/L1 bandwidth tests"<<endl<<endl;
	PerformBandwidthProbeLSU();
*/
	cout<<hLine<<endl
	  <<"Using all zero arrays"<<endl<<endl;
	PerformBandwidthProbeToDRAM(true);  //全零填充的数组
/*
	cout<<hLine<<endl
	  <<"Using nonzero arrays"<<endl<<endl;
	PerformBandwidthProbeToDRAM(false); //非零填充的数组
*/
};
//=============================================================================
