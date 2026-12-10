//
//  main.cpp
//  AArch64-Explore
//
//  由 Maynard Handley 创建于 10/13/21。
//

/*
	这种 C++ 代码设计可能看起来有些故弄玄虚，但请听我
	解释，它确实非常有实用价值。
	C++ 可以隐藏大量繁琐的样板开销，例如非常容易修改
	计数器数值数组及其打印方式，
	这反过来也让快速开展实验变得极为轻松。
	
	这份代码目前处于第三次重构；可能还不是最后一次。
	经过多次不同的尝试后，我们的核心思路/期望是，当执行一项
	新实验时，*所有*修改都可以局限于以下几处：
	- 构造一个新的 probeType 枚举值
	- 从基类 AssemblyProbeData 派生一个 APD 子类
	- 填写 APD 属性、生成该探测对应汇编指令的 Builder 代码，以及所需的探测结果打印输出。
	
	至少，如果有人想进一步改进它，我认为必须做的一点是
	为每个探测（per probe）提供一种更好的方式来配置性能监视器。
	我一直都是以临时凑合的方式，每次切换测试时手动修改全局设置，
	这对目前的目标来说够用了，但从长远来看远谈不上理想。
	
	希望你只需要看一次通用的代码流程（缓冲区分配、设置 JIT、设置性能
	监控、设置循环），之后就再也不用操心这些部分了。
*/

#include <iostream>
#include <cfloat>
#include <libkern/OSCacheControl.h>
using namespace std;

#include "m1cycles.h"
#include "assemblyBuffer.h"
#include "dataBuffer.h"
#include "Probes.h"

//.............................................................................

typedef uint32_t Instruction;
struct AssemblyProbeData{
	int lo, hi, stride;
	void* dataBuffer;
	
	AssemblyProbeData(int hi, int stride=1, void* dataBuffer=NULL):
	  lo(0), hi(hi), stride(stride), dataBuffer(dataBuffer){};
	AssemblyProbeData(int lo, int hi, int stride=1, void* dataBuffer=NULL):
	  lo(lo), hi(hi), stride(stride), dataBuffer(dataBuffer){};
	AssemblyProbeData(){};
	
	virtual uint AssemblyProbeBuild(Instruction* ibuf, ProbeParameters& pp)=0;
	virtual void print(int probeCount, PerformanceCounters& min, PerformanceCounters& mean, PerformanceCounters& max);
};

struct ROBSize_NOPs_APD:AssemblyProbeData{
	using AssemblyProbeData::AssemblyProbeData;
	virtual uint AssemblyProbeBuild(Instruction* ibuf, ProbeParameters& pp);
};

struct ZCL1_Registers_APD:AssemblyProbeData{
	using AssemblyProbeData::AssemblyProbeData;
	virtual uint AssemblyProbeBuild(Instruction* ibuf, ProbeParameters& pp);
};
struct ZCL2_Stack_APD:AssemblyProbeData{
	using AssemblyProbeData::AssemblyProbeData;
	virtual uint AssemblyProbeBuild(Instruction* ibuf, ProbeParameters& pp);
};
struct ZCL3_Stride_APD:AssemblyProbeData{
	using AssemblyProbeData::AssemblyProbeData;
	virtual uint AssemblyProbeBuild(Instruction* ibuf, ProbeParameters& pp);
};

struct TLB_NumSimultaneousLookups_APD:AssemblyProbeData{
	using AssemblyProbeData::AssemblyProbeData;
	virtual uint AssemblyProbeBuild(Instruction* ibuf, ProbeParameters& pp);
};

struct L1D_TestWayPredictor_APD:AssemblyProbeData{
	using AssemblyProbeData::AssemblyProbeData;
	virtual uint AssemblyProbeBuild(Instruction* ibuf, ProbeParameters& pp);
};


void PerformAssemblyProbe(ProbeParameters& pp, Instruction* ibuf);
AssemblyProbeData&
  ConstructAssemblyProbeData(ProbeParameters& pp);
void BuildAssemblyProbe_Wrapper(
  ProbeParameters& pp, AssemblyProbeData& apd, Instruction* ibuf);

//=============================================================================

int main(int argc, const char * argv[]) {

	auto probeType=kL1D_TestWayPredictor_Probe;
		//kTLB_NumSimultaneousLookups_Probe; //kZCL3_Stride_Probe; //kL1CacheStructure_Probe;
	//kStream_Probe; //L1CacheLineLength_Probe; //kMemoryBandwidth_Probe;// kStream_Probe; //kROBSize_NOPs;
	
	setup_performance_counters(kUsePCore, NULL);
	auto dataBuffer=AllocateDataBuffer();
	auto pp=ProbeParameters(probeType, dataBuffer);

	// C 与汇编两种探测的初始化设置差异较大，但各自内部又足够通用，
	// 因此按这种方式将探测划分为两大类是非常合理的。
	if(probeType<kAssemblyProbes){
		PerformCProbe(pp);
// 运行 C 探测时，你需要以 Release 模式编译（原因显而易见）！
	}else{
		auto instructionBuffer
		  =reinterpret_cast<Instruction*>( CreateAssemblyBuffer() );
		if( reinterpret_cast<size_t>(instructionBuffer)==-1 ){
			cout<<"You do not have permission to JIT code.\n"
			<<"Ensure that you are running/debugging as root.\n"
			<<"Ensure that you have removed the hardened runtime fromm XCcode Entitlements!\n";
		}

		PerformAssemblyProbe(pp, instructionBuffer);
// 运行汇编（Asm）探测时，你需要以 Debug 模式编译。
// XXX 我不确定具体原因，大概是某些代码被编译器一路优化成了 NOP，
// 导致测试根本没有运行，测出的耗时基本是随机的。
// 稍后排查并修复。
	}
	return 0;
}
//=============================================================================

// 这些初始值是 Dougall 设定的，但说实话像我这样减半完全没问题。
// 系统噪声实在太小了，即便是减半后的数值也依然绰绰有余！
static const int kInnerCount8192=8192/2;
static const int kOuterCount64=64/2;

static uint BuildPrologue(Instruction* ibuf);
static uint BuildEpilogue(Instruction* ibuf);
static uint BuildOverwriteRegisters(Instruction* ibuf);
static uint BuildReturn(Instruction* ibuf);

void PerformAssemblyProbe(ProbeParameters& pp, Instruction* ibuf){
/*
	通常的循环结构如下：
	- 探测体是一小段代码（几条指令，不包含循环等结构）
	- 我们连续背靠背执行 <probeCount> 个探测体
	将这种结构称为 macroProbe（宏探测）。
	
	对于给定的 macroProbe，我们会累计计数器统计数据。
	考虑到 M1 的可重复性极高，这样做可能有些过度。
	具体步骤为：
	- 启动计数器
	- 运行 macroProbe 共 kInnerLoop 次
	- 结束计数器并得到一组计数器结果
	  （需要除以 kInnerLoop 来进行解读）。
	我们将该过程重复 kOuterLoop 次以收集多组统计数据，
	从而可以根据需要从中提取最大值、最小值或平均值。
	
	因此循环结构如下所示：
	foreach(probeCount){
		foreach (outer loop times){
			启动计数器
			执行 kInnerLoop 次
			结束计数器，并将结果除以 kInnerLoop
		}
		从 kOuterLoop 次计数值中提取平均值、最大值或最小值
		打印结果
	}

*/
	AssemblyProbeData& apd=ConstructAssemblyProbeData(pp);
		
	for(int probeCount=apd.lo; probeCount<=apd.hi; probeCount+=apd.stride){
		pp.probeCount=probeCount;
		BuildAssemblyProbe_Wrapper(pp, apd, ibuf);
		typedef void (*routine_t)(uint64_t, void*);
		auto routine=reinterpret_cast<routine_t>(ibuf);

		// 调用一次以预热缓存（cache）。
		routine(kInnerCount8192, pp.dataBuffer);

		PerformanceCounters pc, min(DBL_MAX), max(0.0), sum(0.0);

		for(int i=0; i<kOuterCount64; i++){
			pc=get_counters();
				routine(kInnerCount8192, pp.dataBuffer);
			pc-=get_counters();
			pc/=kInnerCount8192;
			min=min.Min(pc);
			max=max.Max(pc);
			sum+=pc;
		}
		sum/=kOuterCount64;

		// 经验表明，这三个值通常非常接近；
		// 对大多数用途而言，min 或 sum（即平均值）是最佳选择；但对于
		// 某些用途，你可能需要将 min 与 max 进行对比以观察波动范围。
		// 无论如何，每个探测的 print() 方法都可以自行选择最适合展示的内容。
		
		/*
		经验表明，这三个值通常非常接近；
		对大多数用途而言，min 或 sum（即平均值）是最佳选择；但对于
		某些用途，你可能需要将 min 与 max 进行对比以观察波动范围。
		cout<<probeCount<<"\t"<<sum;
		cout<<probeCount<<"\t"<<min;
		cout<<probeCount<<"\t"<<max;
		*/
		//cout<<probeCount<<"\t"<<max;
		
		apd.print(probeCount, min, sum, max);
	}
}
//-----------------------------------------------------------------------------

void BuildAssemblyProbe_Wrapper(
  ProbeParameters& pp, AssemblyProbeData& apd, Instruction* ibuf){

/*
	我们希望创建如下形式的指令块：
	PROLOGUE  		// 保存所有易失寄存器（volatile registers），以防我们修改到它们
	FREE_REGISTERS  // 将所有寄存器指向 xzr。（参见我的 PDF）
	
	CODE
	
	EPILOGUE	 // 恢复易失寄存器
	RETURN
 
	不同的探测会使用不同的元素，但一个常见的思路是：
	- 强制引入一个延迟（delay），
	- 在该延迟的阴影期（shadow）内运行填充指令（filler），然后
	- 测试填充指令何时开始比该延迟耗时更长（因为此时已经超出了某种
	资源限制）。
 
	有时让一次迭代平滑过渡到下一次迭代会很方便；
	而在另一些时候，你可能希望在连续迭代之间加入某种屏障。

	该指令块会作为一个函数被调用，参数为
	  kInnerCount8192, dataBuffer, d0
	因此在函数入口处，以下寄存器已设置好：
	x0 = kInnerCount8192
	x1 = dataBuffer
//	x0 = data1 中的偏移量
//	x1 = data2 中的偏移量
//	x2 = data1
//	x3 = data2
??	d0 = 合法的 double 值（通常为 1.0）// 也许应该改用 fmov #？
 */

	// 指令缓冲区的各种索引。
	uint o=0, start; int offset;
	
	/* 有关这些 JIT 封装调用的详细信息，请参阅
	   https://developer.apple.com/documentation/apple-silicon/porting-just-in-time-compilers-to-apple-silicon
	*/
	// 授予我们向汇编（asm）缓冲区写入的权限。
	pthread_jit_write_protect_np(false);

	// 将序言（prologue）填入缓冲区。
	o+=BuildPrologue(ibuf+o);
	o+=BuildOverwriteRegisters(ibuf+o);
	start=o;

		// 真正的核心逻辑发生在这里！
		o+=apd.AssemblyProbeBuild(ibuf+o, pp);

	// 将回环跳转（loopback）填入缓冲区（每个探测都需要重复执行很多次
	// 以采集统计数据，因此我们将内层循环代码抽离为公共部分）。
	ibuf[o++] = 0x71000400; // subs w0, w0, #1
	offset=start-o;	assert(offset < 0 && offset > -0x40000); offset&=0x7ffff;
	ibuf[o++] = 0x54000001 | (offset<< 5); // b.ne

	// 将尾声（epilogue）填入缓冲区。
	o+=BuildEpilogue(ibuf+o);
	o+=BuildReturn(ibuf+o);

	// 移除缓冲区写入权限，并确保 I-cache（指令缓存）及相关缓存的一致性。
	pthread_jit_write_protect_np(true);
	sys_icache_invalidate( ibuf, o*sizeof(Instruction) );
}
//=============================================================================
//=============================================================================

static uint BuildPrologue(Instruction* ibuf){
	// TODO: 尚未保存向量寄存器。
	// 之后找时间查一下 godbolt 看看该怎么写。

	uint o=0;

	ibuf[o++] = 0xa9b87bfd; // stp    x29, x30, [sp, #-128]!
	ibuf[o++] = 0xa9016ffc; // stp    x28, x27, [sp, #16]
	ibuf[o++] = 0xa90267fa; // stp    x26, x25, [sp, #32]
	ibuf[o++] = 0xa9035ff8; // stp    x24, x23, [sp, #48]
	ibuf[o++] = 0xa90457f6; // stp    x22, x21, [sp, #64]
	ibuf[o++] = 0xa9054ff4; // stp    x20, x19, [sp, #80]
	ibuf[o++] = 0xa90647f2; // stp    x18, x17, [sp, #96]
	ibuf[o++] = 0xa9073ff0; // stp    x16, x15, [sp, #112]

	return o;
}
//.............................................................................

static uint BuildEpilogue(Instruction* ibuf){
	// TODO: 尚未保存向量寄存器。
	// 之后找时间查一下 godbolt 看看该怎么写。

	uint o=0;

	ibuf[o++] = 0xa9473ff0; // ldp    x16, x15, [sp, #112]
	ibuf[o++] = 0xa94647f2; // ldp    x18, x17, [sp, #96]
	ibuf[o++] = 0xa9454ff4; // ldp    x20, x19, [sp, #80]
	ibuf[o++] = 0xa94457f6; // ldp    x22, x21, [sp, #64]
	ibuf[o++] = 0xa9435ff8; // ldp    x24, x23, [sp, #48]
	ibuf[o++] = 0xa94267fa; // ldp    x26, x25, [sp, #32]
	ibuf[o++] = 0xa9416ffc; // ldp    x28, x27, [sp, #16]
	ibuf[o++] = 0xa8c87bfd; // ldp    x29, x30, [sp], #128

	return o;
}
//.............................................................................

static uint BuildOverwriteRegisters(Instruction* ibuf){
	uint o=0;

	// x0 和 x1 作为函数参数已被占用。
	// 不要覆盖 sp=x31！
	// 我们会覆盖 x29（帧指针）、x30（lr），以及
	// x8（间接结果寄存器）、x16/x17（链接器桩代码 linker veneers）、x18（平台寄存器）。
	// 使用这些寄存器都不应该有问题，并且这能让我们以最简单的方式
	// 编写汇编指令。
	for(uint i=2; i<31; i++){
		ibuf[o++] = 0xd2800000 | i; // mov xi, #0
	}

	// 尚不完全确定是否需要释放（先写后用）向量寄存器，
	// 或 nzcv，不过稳妥起见还是一并处理。
	for(uint i=0; i<32; i++){
		ibuf[o++] = 0x9e6703e0 | i ; // fmov di, xzr
//		ibuf[o++] = 0x4ea11c20 | i;  // mov.16b vi, v1
	}
	
	ibuf[o++] = 0xeb00001f; // cmp x0, x0

	return o;
}
//.............................................................................

static uint BuildReturn(Instruction* ibuf)
{
	uint o=0;
	ibuf[o++] = 0xd65f03c0; // ret
	return o;
}
//=============================================================================

AssemblyProbeData&
  ConstructAssemblyProbeData(ProbeParameters& pp){
	
	switch(pp.probeType){
	case kROBSize_NOPs_Probe:{
		static auto adp=ROBSize_NOPs_APD(3600, 20, (void*)NULL);
		return adp;
	}
	case kZCL1_Registers_Probe:{
		static auto adp=ZCL1_Registers_APD(400, 1, (void*)NULL);
		return adp;
	}
	case kZCL2_Stack_Probe:{
		static auto adp=ZCL2_Stack_APD(400, 1, (void*)NULL);
		return adp;
	}
	case kZCL3_Stride_Probe:{
		static auto adp=ZCL3_Stride_APD(400, 1, (void*)NULL);
		return adp;
	}
	case kTLB_NumSimultaneousLookups_Probe:{
		static auto adp=TLB_NumSimultaneousLookups_APD(400, 1, (void*)NULL);
		return adp;
	}
	case kL1D_TestWayPredictor_Probe:{
		static auto adp=L1D_TestWayPredictor_APD(8*400, 64, (void*)NULL);
		return adp;
	}
	case kCurrentAssemblyProbe:
	default:
		exit(1);
	}
}
//.............................................................................

void AssemblyProbeData::print(int probeCount, PerformanceCounters& min, PerformanceCounters& mean, PerformanceCounters& max)
{
	//cout<<probeCount<<"\t"<<min;
	cout<<fixed<<setprecision(0)<<setw(4)
		<<probeCount<<"\t"<<min.cycles()
		<<"\t"<<min.valuesC()[1]
		<<endl;
}

//-----------------------------------------------------------------------------

uint ROBSize_NOPs_APD::AssemblyProbeBuild(Instruction* ibuf, ProbeParameters& pp)
{
	uint o=0;
	
	for(int i=0; i<pp.probeCount; i++){
		ibuf[o++] = 0xd503201f; // nop
	}
	return o;
}
//-----------------------------------------------------------------------------

uint ZCL1_Registers_APD::AssemblyProbeBuild(Instruction* ibuf, ProbeParameters& pp)
{
	uint o=0;

	// 将 x1 复制到 x2
	ibuf[o++] = 0xaa0103e2; // mov x2, x1

//	ibuf[o++] = 0xaa0103e3; // mov x3, x1
//	ibuf[o++] = 0xaa0103e4; // mov x4, x1
	ibuf[o++] = 0x91010023; // add x3, x1, #64
//	ibuf[o++] = 0x91010024; // add x4, x1, #64
	ibuf[o++] = 0x91010025; // add x5, x1, #64
	ibuf[o++] = 0x91020026; // add x6, x1, #128
	ibuf[o++] = 0x91030027; // add x7, x1, #192
	ibuf[o++] = 0xd280002a; // mov x10, #1

#if 0
	for(int i=0; i<pp.probeCount; i++){
/*
// 无法激活 ZCL —— 地址并非“显而易见地”匹配
		ibuf[o++] = 0xf9000021; // str x1, [x1]
		ibuf[o++] = 0xf9400042; // ldr x2, [x2]
*/

/*
// 可激活 ZCL（但校验较慢）
		ibuf[o++] = 0xf9000041; // str x1, [x2]
		ibuf[o++] = 0xf9400042; // ldr x2, [x2]
*/
/*
// 可激活 ZCL（校验更快）
		ibuf[o++] = 0xf9000041; // str x1, [x2]
		ibuf[o++] = 0xf9400041; // ldr x1, [x2]

		ibuf[o++] = 0xf9000083; // str x3, [x4]
		ibuf[o++] = 0xf9400083; // ldr x3, [x4]
*/

/*
// 现在改用 FP/SIMD 寄存器
// 两种情况都看不到加速。
// 地址并非显而易见地相同
//		ibuf[o++] = 0x3d800020; // str q0, [x1]
//		ibuf[o++] = 0x3dc00040; // ldr q0, [x2]

// 显而易见地使用相同地址：
		ibuf[o++] = 0x3d800020; // str q0, [x1]
		ibuf[o++] = 0x3dc00020; // ldr q0, [x1]
*/

		ibuf[o++] = 0xf9000041; // str x1, [x2]
		ibuf[o++] = 0x91002042; // add x2, x2, #8
		ibuf[o++] = 0xf85f8041; // ldur x1, [x2, #-8]
	}
	return o;
#endif //0

//......................
	enum LSType{
		kIndependentLoadsAndStores,
		kStoreSameAddressDiftRegister,
		kStoreSameAddressSameRegister,
		kLoadDiftAddressSameRegister,
		kLoadSameAddressSameRegister,
		kLoadFeedsStoreData,
		kStoreAddressMatchesLoadAddress,
		kStoreAddressMatchesLoadAddressWithDIV,
		kStoreAddressRegMatchesLoadAddressRegWithDIV,
		kStoreAddressRegMatchesLoadAddressReg,
		};

	auto lsType=kStoreAddressRegMatchesLoadAddressReg;
	switch(lsType){

	case kIndependentLoadsAndStores:
// (a) 彼此独立的 load 与 store
// 两个 load，两个 store，每个循环体耗时 1 个周期
		for(int i=0; i<pp.probeCount; i++){
			ibuf[o++] = 0xf9000020; // str x0, [x1]
			ibuf[o++] = 0xf90000a0; // str x0, [x5]
			ibuf[o++] = 0xf94000d0; // ldr x16, [x6]
			ibuf[o++] = 0xf94000f1; // ldr x17, [x7]
		}break;

	case kStoreSameAddressDiftRegister:
// (b) 现在写入同一地址（但未使用相同的地址寄存器）
// 两个 load，两个 store，同样每个循环体耗时 1 个周期
// M1 可以“合并（consolidate）”这两次 store，无需串行化
		for(int i=0; i<pp.probeCount; i++){
			ibuf[o++] = 0xf9000020; // str x0, [x1]
			ibuf[o++] = 0xf9000040; // str x0, [x2]
			ibuf[o++] = 0xf94000d0; // ldr x16, [x6]
			ibuf[o++] = 0xf94000f1; // ldr x17, [x7]
		}break;

	case kStoreSameAddressSameRegister:
// (c) 现在写入同一地址（使用相同的地址寄存器）
// 两个 load，两个 store，同样每个循环体耗时 1 个周期
// M1 可以“合并（consolidate）”这两次 store，无需串行化
// 理论上前端可以“剪除（prune）”这种情况，从而净剩下 3 个 LSU 操作
// （并获得更高吞吐量？），但我们并未观察到这种现象。
		for(int i=0; i<pp.probeCount; i++){
			ibuf[o++] = 0xf9000020; // str x0, [x1]
			ibuf[o++] = 0xf9000020; // str x0, [x1]
			ibuf[o++] = 0xf94000d0; // ldr x16, [x6]
			ibuf[o++] = 0xf94000f1; // ldr x17, [x7]
		}break;

	case kLoadDiftAddressSameRegister:
// (d) 现在加载到同一个寄存器（来自不同的地址）
// 两个 load，两个 store，同样每个循环体耗时 1 个周期
// 理论上前端可以“剪除（prune）”前一条 load，从而净剩下 3 个 LSU 操作
// （并获得更高吞吐量？），但我们并未观察到这种现象。
// （当然前一条 load 仍需经过 TLB 检查，所以并非微不足道……）
		for(int i=0; i<pp.probeCount; i++){
			ibuf[o++] = 0xf9000020; // str x0, [x1]
			ibuf[o++] = 0xf9000020; // str x0, [x1]
			ibuf[o++] = 0xf94000d0; // ldr x16, [x6]
			ibuf[o++] = 0xf94000f0; // ldr x16, [x7]
		}break;

	case kLoadSameAddressSameRegister:
// (d) 现在写入同一地址（使用相同的地址寄存器）
// 两个 load，两个 store，同样每个循环体耗时 1 个周期
// M1 可以“合并（consolidate）”这两次 store，无需串行化
// 理论上前端可以“剪除（prune）”这种情况，从而净剩下 3 个 LSU 操作
// （并获得更高吞吐量？），但我们并未观察到这种现象。
// 这种情况更简单，因为没有 TLB 问题！
		for(int i=0; i<pp.probeCount; i++){
			ibuf[o++] = 0xf9000020; // str x0, [x1]
			ibuf[o++] = 0xf9000020; // str x0, [x1]
			ibuf[o++] = 0xf94000d0; // ldr x16, [x6]
			ibuf[o++] = 0xf94000d0; // ldr x16, [x6]
		}break;

	case kLoadFeedsStoreData:
// (e) 现在写入同一地址（使用相同的地址寄存器）
// 两个 load，两个 store，同样每个循环体耗时 1 个周期
// 依然没有问题。每个 x0 都会加载到不同的物理寄存器，
// 没有什么是无法轻松排队的。
		for(int i=0; i<pp.probeCount; i++){
			ibuf[o++] = 0xf9000020; // str x0, [x1]
			ibuf[o++] = 0xf9000020; // str x0, [x1]
			ibuf[o++] = 0xf94000c0; // ldr x0, [x6]
			ibuf[o++] = 0xf94000f1; // ldr x17, [x7]
		}break;

	case kStoreAddressMatchesLoadAddress:
// (f) 现在是棘手的情况。
// 写入到与 load 相同的地址。
// 按朴素方式，load 必须在 store 之后串行执行，我们观察到的正是如此。
// 长期来看，每对 load/store 耗时 6 个周期。
		for(int i=0; i<pp.probeCount; i++){
			ibuf[o++] = 0xf9000021; // str x1, [x1]
			ibuf[o++] = 0xf9400042; // ldr x2, [x2]
		}break;

	case kStoreAddressMatchesLoadAddressWithDIV:
// (g) 现在是棘手的情况
// 写入到与 load 相同的地址，但额外加入 DIV 作为工作负载
// 按朴素方式，load 必须在 store 之后串行执行，我们观察到的正是如此。
// 但 DIV 可以与 store 重叠执行，因此大约为 ~3+8 个周期。
		for(int i=0; i<pp.probeCount; i++){
			ibuf[o++] = 0xf9000021; // str x1, [x1]
			ibuf[o++] = 0xf9400042; // ldr x2, [x2]
			ibuf[o++] = 0x9aca0842; // udiv x2, x2, x10
		}break;

	case kStoreAddressRegMatchesLoadAddressRegWithDIV:
// (h) 现在是棘手的情况（但 ZCL 救了我们）。
// 写入到与 load 相同的地址，但额外加入 DIV 作为工作负载
// 按朴素方式，load 必须在 store 之后串行执行。
// 但 ZCL 能够识别出 store 向 load 提供数据，因此大约为 ~5.5 个周期
// 加入 8 条 NOP 将 STR 和 LDR 隔开，周期数会进一步下降，
// 降至 ~3 个周期。
		for(int i=0; i<pp.probeCount; i++){
			ibuf[o++] = 0xf9000021; // str x1, [x2]
			ibuf[o++] = 0xf9400042; // ldr x2, [x2]
			/*
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			*/
			ibuf[o++] = 0x9aca0842; // udiv x2, x2, x10
		}break;
		
		case kStoreAddressRegMatchesLoadAddressReg:
		for(int i=0; i<pp.probeCount; i++){
/*
// 无法激活 ZCL —— 地址并非“显而易见地”匹配
// 每对 load/store 约 ~7 个周期
			ibuf[o++] = 0xf9000021; // str x1, [x1]
			ibuf[o++] = 0xf9400042; // ldr x2, [x2]
*/
/*
// 也许激活了 ZCL —— 但 x2 看起来发生了变化，因此校验较慢？
// 每对 load/store 依然约 ~7 个周期，但加快了 DIV 的情况。
			ibuf[o++] = 0xf9000041; // str x1, [x2]
			ibuf[o++] = 0xf9400042; // ldr x2, [x2]
*/
// 激活 ZCL（校验更快）
// ~5 个周期
			ibuf[o++] = 0xf9000041; // str x1, [x2]
			ibuf[o++] = 0xf9400041; // ldr x1, [x2]
// 对比以下写法：
			//ibuf[o++] = 0xf9000041; // str x1, [x2]
			//ibuf[o++] = 0xf9400021; // ldr x1, [x1]
// 模式相同，就 LSU、LSDP 等而言值也相同（x1=x2）
// 这段代码运行在 ~7 个周期，因为地址寄存器不匹配导致前端
// 无法触发 ZCL。

// 前端能否追踪地址的微小变化？
// 专利上说是可以的，但实验表明目前还不行：
// 无论是否包含下面用来尝试激活那项 2012 年专利的 NOP 指令，
// 我们得到的结果都一样（依然是通常的 ~7 个周期）。
			/*
			ibuf[o++] = 0xf9000041; // str x1, [x2]
			ibuf[o++] = 0x91002042; // add x2, x2, #8

			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop

			ibuf[o++] = 0xf85f8041; // ldur x1, [x2, #-8]
			ibuf[o++] = 0xd1002042; // sub x2, x2, #8

			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			*/
// FP（浮点）情况如何？
// 地址寄存器不匹配：7 个周期
	//	ibuf[o++] = 0x3d800020; // str q0, [x1]
	//	ibuf[o++] = 0x3dc00040; // ldr q0, [x2]

// 地址寄存器匹配：同样是 7 个周期，因此没有触发 ZCL
	//	ibuf[o++] = 0x3d800020; // str q0, [x1]
	//	ibuf[o++] = 0x3dc00020; // ldr q0, [x1]
		}break;
		
	}return o;
}
//-----------------------------------------------------------------------------

uint ZCL2_Stack_APD::AssemblyProbeBuild(Instruction* ibuf, ProbeParameters& pp)
{
// 注意，这里我们假设栈指针下方存在一个“足够大”的红区（red zone），
// 这在生产代码中是很危险的做法，但做实验测试完全够用了！
	uint o=0;
	
	for(int i=0; i<pp.probeCount; i++){
// 先压栈（store 到栈）再出栈（从栈 load）。
// 没有 NOP 时（ZCL 未介入）耗时 7 个周期，加上 NOP 后耗时
// ~2.5 个周期。
// 无论有没有 NOP，FP 都不会获得加速。
			ibuf[o++] = 0xa9016ffc; // stp  x28, x27, [sp, #-16]
			//ibuf[o++] = 0xad3d87e0; // stp 	q0, q1, [sp, #-80]
			
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop

			ibuf[o++] = 0xa9416ffc; // ldp  x28, x27, [sp, #-16]
			//ibuf[o++] = 0xad7d87e0; // ldp  q0, q1, [sp, #-80]

			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
			ibuf[o++] = 0xd503201f; // nop
	}
	return o;
}
//-----------------------------------------------------------------------------

uint ZCL3_Stride_APD::AssemblyProbeBuild(Instruction* ibuf, ProbeParameters& pp)
{
	uint o=0;

	// 相应地填充 dataBuffer。
	void** dataBuffer=static_cast<void**>(pp.dataBuffer);
	for(int i=0; i<pp.probeCount*2; i++){
		dataBuffer[i]=&dataBuffer[i+1];
	}
	// 注意（一如既往），x1 将保存 dataBuffer 的地址。

	ibuf[o++] = 0xd280002a; // mov x10, #1
	ibuf[o++] = 0xaa0103e2; // mov x2, x1

	for(int i=0; i<pp.probeCount; i++){
		ibuf[o++] = 0xf9400042; // ldr x2, [x2]
		// 喜欢的话可以穿插一些 NOP……
		//ibuf[o++] = 0x9b0a7c42; // mul x2, x2, x10
		ibuf[o++] = 0x9aca0842; // udiv x2, x2, x10
		// 喜欢的话可以穿插一些 NOP……
	}

	return o;
}
//-----------------------------------------------------------------------------

uint TLB_NumSimultaneousLookups_APD::AssemblyProbeBuild(Instruction* ibuf, ProbeParameters& pp)
{
	uint o=0;
	
	// 创建一个偏移 32K 的基址，因为无法在 load 指令中
	// 直接编码这么大的偏移量。
	ibuf[o++] = 0x91402023; // add x3, x1, #8, lsl #12     ; =32768

	ibuf[o++] = 0xd2880a04; // mov x4, #16464
	ibuf[o++] = 0xd2901405; // mov x5, #32928
	
	for(int i=0; i<pp.probeCount; i++){
// 对同一页执行三次 load。耗时 1 个周期。
/*
		ibuf[o++] = 0xf9400022; // ldr x2, [x1]
		ibuf[o++] = 0xf9400422; // ldr x2, [x1, #8]
		ibuf[o++] = 0xf9400822; // ldr x2, [x1, #16]
*/
// 对两个页执行三次 load。耗时 1.4 个周期。
/*
		ibuf[o++] = 0xf9400022; // ldr x2, [x1]
		ibuf[o++] = 0xf9400422; // ldr x2, [x1, #8]
		ibuf[o++] = 0xf9600022; // ldr x2, [x1, #16384]
*/
// 对三个页执行三次 load。耗时 2.5 个周期。
/*
		ibuf[o++] = 0xf9400022; // ldr x2, [x1]
		ibuf[o++] = 0xf9600022; // ldr x2, [x1, #16384]
		ibuf[o++] = 0xf9400062; // ldr x2, [x3]
*/
// 最坏可能情况。不断改变页地址，使得页查询无法复用。
/*
		ibuf[o++] = 0xf9400022; // ldr x2, [x1, #0]
		ibuf[o++] = 0xf8646822; // ldr x2, [x1, x4]
		ibuf[o++] = 0xf8656822; // ldr x2, [x1, x5]
		ibuf[o++] = 0x91403021; // add x1, x1, #12, lsl #12    ; =49152
			// 在 8 页处回绕：每周期 2 次 load。队列条目频繁命中
		ibuf[o++] = 0x926ef821; // and x1, x1, #0xfffffffffffdffff
			// 在 16 页处回绕：每周期 1 次 load。队列条目从不命中。
		//ibuf[o++] = 0x926df821; // and x1, x1, #0xfffffffffffbffff
			// 在 32 页处回绕：每 2 个周期 1 次 load。每次 load 都发生 Replay（重放）？
		//ibuf[o++] = 0x926cf821; // and x1, x1, #0xfffffffffff7ffff
			// 在 64 页处回绕：每 2 个周期 1 次 load。每次 load 都发生 Replay（重放）？
		//ibuf[o++] = 0x926bf821; // and x1, x1, #0xffffffffffefffff
*/
// 哦不，上面还不是最坏情况。情况还可以变得更糟得多！
// 如果我们让一次 load 跨越页边界会怎样？
// 这会迫使微码（microcode）介入，每次跨页 load 耗时约 ~31 个周期。

		ibuf[o++] = 0xf9400022; // ldr x2, [x1]
		ibuf[o++] = 0xf9400022; // ldr x2, [x1]
		ibuf[o++] = 0xf85ff062; // ldur x2, [x3, #-1]
		
	}
	return o;
}
//-----------------------------------------------------------------------------

uint L1D_TestWayPredictor_APD::AssemblyProbeBuild(Instruction* ibuf, ProbeParameters& pp)
{
	uint o=0;

	// 相应地填充 dataBuffer。
	uint64_t* dataBuffer=static_cast<uint64_t*>(pp.dataBuffer);
	for(int i=0; i<1000000; i++){
		// 这将填充 56M 字节，而缓冲区大小为 256MB，因此足够容纳。

		dataBuffer[0]=(16119L<<32)|26296;
		dataBuffer[1]=(29134L<<32)|16716;
		dataBuffer[2]=(27337L<<32)|19203;
		dataBuffer[3]=(22781L<<32)| 1290;
		dataBuffer[4]=(26336L<<32)|15258;
		dataBuffer[5]=( 1981L<<32)| 6166;
		dataBuffer[6]=( 1030L<<32)|13888;
/*
		dataBuffer[0]=0;
		dataBuffer[1]=0;
		dataBuffer[2]=0;
		dataBuffer[3]=0;
		dataBuffer[4]=0;
		dataBuffer[5]=0;
		dataBuffer[6]=0;
*/
		dataBuffer+=7;
	}
	// 注意（一如既往），x1 将保存 dataBuffer 的地址。
	ibuf[o++] = 0x91000025; // add x5, x1, #0
	ibuf[o++] = 0x91010026; // add x6, x1, #64
	ibuf[o++] = 0x91020027; // add x7, x1, #128
	ibuf[o++] = 0x91030028; // add x8, x1, #192
	ibuf[o++] = 0x91040029; // add x9, x1, #256
	ibuf[o++] = 0x9105002a; // add x10, x1, #320
	// 偏移 x9 和 x10，使它们位于与 x5 和 x6 不同的 bank 中
	ibuf[o++] = 0x91004129; // add x9, x9, #16
	ibuf[o++] = 0x9100414a; // add x10, x10, #16
	
	ibuf[o++] = 0xd2800004; // mov x4, #0

	for(int i=0; i<pp.probeCount; i+=64){
		// 我们特意希望 x1 持续向前遍历整个缓冲区，
		// 而不是在每次循环开始时重置。
		ibuf[o++] = 0xf8401434; // ldr x20, [x1], #1

		for(int j=0; j<64; j++){
			ibuf[o++] = 0xb3730a84; // bfi x4, x20, #13, #3
			ibuf[o++] = 0x93d40694; // ror x20, x20, #1

			ibuf[o++] = 0x386468af; // ldrb w15, [x5, x4]
			ibuf[o++] = 0x386468d0; // ldrb w16, [x6, x4]
			ibuf[o++] = 0x386468f1; // ldrb w17, [x7, x4]
			ibuf[o++] = 0x38646912; // ldrb w18, [x8, x4]
			ibuf[o++] = 0x38646933; // ldrb w19, [x9, x4]
			ibuf[o++] = 0x38646955; // ldrb w21, [x10, x4]
		}
	}
	return o;
}
//=============================================================================
