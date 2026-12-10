/*
 * 由 D. Lemire 改编
 * 源自：
 * Duc Tri Nguyen (CERG GMU)
 * 源自：
 * Dougall Johnson
 * https://gist.github.com/dougallj/5bafb113492047c865c0c8cfbc930155#file-m1_robsize-c-L390
 *
 */
//.............................................................................
#pragma mark 简介
/*
	这段代码比预想的要杂乱得多，因为归根结底它必须：
	(a) 链接到一个 Apple 私有动态库（dylib）
	(b) 创建可从外部调用、并指向该动态库内部的函数原型。
	
	第一组 KPERF_LIST 宏为我们提供函数原型声明。
	第二组（非常类似的）KPERF_LIST 宏负责链接到该动态库中的符号。
	
	执行流程为：在启动时，外部代码调用 setup_performance_counters()，它会：
	- 将线程强制调度到 P-core 上运行
	- 挂载到性能计数器动态库（dylib）
	- 配置性能计数器

	整个过程中唯一值得关注的部分是配置计数器。
	从 M1 开始总共有十个计数器，其中两个是固定功能的，八个是可配置的。
	每个可配置计数器都会被设置用于统计某一个计数器事件。
	部分事件只能由特定的计数器捕获，而不能由其他计数器捕获。
	
	计数器可以配置为捕获不同的异常级别（exception levels）。
	我们只希望捕获用户态 64 位代码中的事件（不包含操作系统内核事件！）。
	
	你唯一可能需要修改的调用是 MY_configure_rdtsc()。
*/
//.............................................................................

#include <vector>
#include <stdio.h>
#include <stdlib.h>
#include <cfloat>

#include <dlfcn.h>
#include <pthread.h>

#include "m1cycles.h"

//=============================================================================

// 声明性能计数器相关例程（因为 Apple 未提供头文件）。
#define F(ret, name, ...)                                                   	\
typedef ret name##proc(__VA_ARGS__);											\
static name##proc *name;

#define KPERF_LIST                                                             	\
	/* 返回类型, 名称, 参数列表 */                                         	\
	F(int, kpc_get_counting, void)                                              \
  	F(int, kpc_force_all_ctrs_set, int)                                         \
  	F(int, kpc_set_counting, uint32_t)                                          \
  	F(int, kpc_set_thread_counting, uint32_t)                                   \
  	F(int, kpc_set_config, uint32_t, void *)                                    \
  	F(int, kpc_get_config, uint32_t, void *)                                    \
  	F(int, kpc_set_period, uint32_t, void *)                                    \
  	F(int, kpc_get_period, uint32_t, void *)                                    \
  	F(uint32_t, kpc_get_counter_count, uint32_t)                                \
  	F(uint32_t, kpc_get_config_count, uint32_t)                                	\
  	F(int, kperf_sample_get, int *)                                           	\
  	F(int, kpc_get_thread_counters, int, unsigned int, void *)
KPERF_LIST

// 现在定义这些例程（在加载动态库后通过展开此宏完成绑定）
#undef F
#define F(ret, name, ...)                                                      	\
	name=( name##proc*)(dlsym(kperf, #name) );                                  \
	if(name==NULL){                                                            	\
		printf("%s = %p\n", #name, (void*)name );                              	\
		return;                                                              	\
  	}

//-----------------------------------------------------------------------------
#pragma mark 事件定义

// 这是一个非常不完整的、可被计数的事件列表。
// 对其他事件的调查仍在进行中。
// 最直接有用的事件包括：
//  cycles  -- 含义显而易见。始终位于索引 [0]。
//  retired -- 统计*非推测执行*的已退休指令数。始终位于索引 [1]。
#define CPMU_NONE 0
#define CPMU_CORE_retired 		0x01
#define CPMU_CORE_CYCLE 		0x02

// INST_A64 统计已译码的 A64 指令数（因此包含推测执行的指令，且位于微操作拆分/融合之前）
#define CPMU_INST_A64 0x8c
#define CPMU_INST_BRANCH 0x8d
#define CPMU_SYNC_DC_LOAD_MISS 0xbf
#define CPMU_SYNC_DC_STORE_MISS 0xc0
#define CPMU_SYNC_DTLB_MISS 0xc1
#define CPMU_SYNC_ST_HIT_YNGR_LD 0xc4
#define CPMU_SYNC_BR_ANY_MISP 0xcb
#define CPMU_FED_IC_MISS_DEM 0xd3
#define CPMU_FED_ITLB_MISS 0xd4
//.............................................................................

// 我们只希望捕获用户态 64 位代码中的事件。
#define CFGWORD_EL0A32EN_MASK (0x10000)
#define CFGWORD_EL0A64EN_MASK (0x20000)
#define CFGWORD_EL1EN_MASK (0x40000)
#define CFGWORD_EL3EN_MASK (0x80000)
#define CFGWORD_ALLMODES_MASK (0xf0000)

#define KPC_CLASS_FIXED (0)
#define KPC_CLASS_CONFIGURABLE (1)
#define KPC_CLASS_POWER (2)
#define KPC_CLASS_RAWPMU (3)
#define KPC_CLASS_FIXED_MASK (1u << KPC_CLASS_FIXED)
#define KPC_CLASS_CONFIGURABLE_MASK (1u << KPC_CLASS_CONFIGURABLE)
#define KPC_CLASS_POWER_MASK (1u << KPC_CLASS_POWER)
#define KPC_CLASS_RAWPMU_MASK (1u << KPC_CLASS_RAWPMU)

// 临时将掩码设为所有异常级别（ALL exception levels），以便在我摸清这些计数器的期间
// 尽可能捕获到任何事件。
//#define CFGWORD_exceptionLevel_mask CFGWORD_EL0A64EN_MASK
#define CFGWORD_exceptionLevel_mask CFGWORD_ALLMODES_MASK



#define KPC_class_mask (KPC_CLASS_CONFIGURABLE_MASK | KPC_CLASS_FIXED_MASK)
//.............................................................................

//#define COUNTERS_COUNT 10
#define CONFIG_COUNT    8

// 我们定义了两个并行数组
//  counters[01 2..9]
//  config  [01 2..9]
// counters 的 [01] 元素固定始终为周期数（cycles）与已退休指令数（retireds）。
// [2..9] 元素是可配置的，需要在 config 中进行定义。
// 按如下方式组织是保持代码清晰、避免混乱的最简单方法。
// 我们定义了两块存储区以及三个指针：
//  countersF(ixed 固定计数器)
//  countersC(onfigurable 可配置计数器) 以及
//  configC(onfigurable 可配置项)
uint64_t  g_countersA[COUNTERS_COUNT];
uint64_t  g_configA  [COUNTERS_COUNT];
uint64_t* g_countersF=g_countersA;
uint64_t* g_countersC=g_countersA+2;
uint64_t* g_configC  =g_configA;

static void init_rdtsc(int const* eventsArray);
static void configure_rdtsc();
static void default_configure_rdtsc(void);
//=============================================================================

// 这是用于设置/初始化性能计数器的外部接口。
void setup_performance_counters(bool fUsePCore, int const* eventsArray){

	// 步骤 (1) 将代码强制调度到 P-core 或 E-core 上运行
  	if(fUsePCore){
    	pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
  	}else{
    	pthread_set_qos_class_self_np(QOS_CLASS_BACKGROUND, 0);
  	}
	
	// 步骤 (2) 初始化性能计数器。
  	init_rdtsc(eventsArray);
}
//-----------------------------------------------------------------------------

// 这是用于读取性能计数器的外部接口。
PerformanceCounters get_counters(void){

	// 一次性初始化：

	// Mach 时间单位与纳秒之间的换算系数。
	static double kTBtoNS=0;
	if(kTBtoNS==0){
		mach_timebase_info_data_t timebase;
        mach_timebase_info(&timebase);
        kTBtoNS=(1.*timebase.numer)/timebase.denom;
	}
  	static auto warned=false;
    if(!warned){
		if( kpc_get_thread_counters(0, COUNTERS_COUNT, g_countersA) ){
			printf("kpc_get_thread_counters failed, run as sudo?\n");
			warned=true;
		}
	}
	//...........................................................................

	// 获取时间戳：
	auto realtime_ns=mach_absolute_time()*kTBtoNS;
	
	// 以及性能计数器数值。
	// 此处不再做繁琐的错误检查——请务必留意首次调用时的警告信息！
	auto error=kpc_get_thread_counters(0, COUNTERS_COUNT, g_countersA);
	assert(error==0);

	return PerformanceCounters{g_countersA, realtime_ns};
}
//=============================================================================

static void init_rdtsc(int const* eventsArray){
	static int fFirstTimeInitialization=true;
	if(fFirstTimeInitialization){
		// 步骤 1 - 挂载到动态库（dylib）
		static char kperfPath[]=
		  "/System/Library/PrivateFrameworks/kperf.framework/Versions/A/kperf";
		void* kperf=dlopen(kperfPath, RTLD_LAZY);
		if( !kperf ){
			printf("kperf = %p\n", kperf);
			return;
		}
		KPERF_LIST
	
		// 步骤 2 - 验证性能计数器硬件规格是否符合预期。
		if( kpc_get_counter_count(KPC_class_mask)!=COUNTERS_COUNT ){
			printf("wrong fixed counters count\n");
			return;
		}
		if( kpc_get_config_count(KPC_class_mask)!=CONFIG_COUNT ){
			printf("wrong fixed config count\n");
			return;
		}
		fFirstTimeInitialization=false;
	}

	// 步骤 3 - 按我们的需求配置计数器。
	if(eventsArray==NULL){
		default_configure_rdtsc();
	}else{
		for(auto i=0; i<CONFIG_COUNT; i++){
			g_configC[i]=eventsArray[i];
		}
	}
	// 将异常级别设为我们唯一关心的情形。
	for(auto i=0; i<CONFIG_COUNT; i++){
		g_configA[i]|=CFGWORD_exceptionLevel_mask;
	}

  	configure_rdtsc();
}
//.............................................................................

// 在 OS 或 Xcode 更新后，以下某次调用在首次运行时失败是很常见的现象。
// 重试一次通常就能消除无论是什么原因导致的（安全性？）问题。
// 真是太感谢 Apple 了。
static void configure_rdtsc(){
	if( kpc_set_config(KPC_class_mask, g_configA) ){
		printf("kpc_set_config failed\n");
		return;
	}
  	if( kpc_force_all_ctrs_set(1) ){
    	printf("kpc_force_all_ctrs_set failed\n");
    	return;
  	}
	if( kpc_set_counting(KPC_class_mask) ){
    	printf("kpc_set_counting failed\n");
		return;
  	}
	if( kpc_set_thread_counting(KPC_class_mask) ){
    	printf("kpc_set_thread_counting failed\n");
    	return;
  	}
}
//=============================================================================
// 源自 /usr/share/kpep/a14.plist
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

// 待办（xxx）：在此填入更有用的默认配置
static void default_configure_rdtsc(){
	// 我们无需在此应用 CFGWORD_EL0A64EN_MASK，后续会自动统一加上。
	
	// 以下是我们无法修改的固定配置。
	// 但请注意，目前尚不清楚它们是统计所有周期与已退休指令，
	// 还是会遵循某种（不可修改的）掩码……
  	//g_configF[0] = CPMU_CORE_CYCLE;	| CFGWORD_EL0A64EN_MASK;
  	//g_configF[0] = CPMU_CORE_retired;	| CFGWORD_EL0A64EN_MASK;

	g_configC[0]=MAP_LDST_UOP;
	g_configC[1]=LD_UNIT_UOP;
	g_configC[5]=INST_LDST;
	g_configC[2]=L1D_CACHE_MISS_LD;

	g_configC[3]=ST_MEMORY_ORDER_VIOLATION_NONSPEC;
	g_configC[4]=ST_UNIT_UOP;
	g_configC[6]=L1D_CACHE_MISS_ST;
	g_configC[7]=L1D_CACHE_WRITEBACK;
	//[7]
}
//=============================================================================

pair<double, double> CycleAverager::operator()(std::function<void(void)> probe){
	auto outerCount=this->outerCount;
	PerformanceCounters pc, min(DBL_MAX), max(0.0), sum(0.0);

	// 先执行一次以预热缓存、分支预测器等微架构状态。
	pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
			probe();

	for(auto i=0; i<outerCount; i++){
	pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
		pc=get_counters();

			auto innerCount=this->innerCount;
			for(auto j=0; j<innerCount; j++){
				probe();
			}

		pc-=get_counters();
		min =min.Min(pc);
		max =max.Max(pc);
		sum+=pc;
//cout<<"min "<<min<<"  innerCount"<<innerCount<<endl;
//cout<<"max"<<max<<endl;
	}
	min/=innerCount;
	max/=innerCount;
	sum/=innerCount;
	sum/=outerCount;
//cout<<min<<endl;
//cout<<max<<endl;
/*cout<<setw(20)<<min.valuesA[2]
	<<setw(16)<<min.valuesA[3]
	<<setw(16)<<min.valuesA[4]
	<<setw(16)<<min.valuesA[5]<<endl;*/
	switch(this->averagingMethod){
		case kMean: return pair(sum.cycles(), sum.realtime_ns);
		case kMin:  return pair(min.cycles(), min.realtime_ns);
		case kMax:  return pair(max.cycles(), max.realtime_ns);
		default: 	return pair(0,0);
	}
}

pair<counters_t, double> CycleAverager::operator()(std::function<void(void)> probe, int){
	auto outerCount=this->outerCount;
	PerformanceCounters pc, min(DBL_MAX), max(0.0), sum(0.0);

	// 先执行一次以预热缓存、分支预测器等微架构状态。
	pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
			probe();

	for(auto i=0; i<outerCount; i++){
	pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
		pc=get_counters();

			auto innerCount=this->innerCount;
			for(auto j=0; j<innerCount; j++){
				probe();
			}

		pc-=get_counters();
		min =min.Min(pc);
		max =max.Max(pc);
		sum+=pc;
//cout<<"min "<<min<<"  innerCount"<<innerCount<<endl;
//cout<<"max"<<max<<endl;
	}
	min/=innerCount;
	max/=innerCount;
	sum/=innerCount;
	sum/=outerCount;
//cout<<min<<endl;
//cout<<max<<endl;
/*cout<<setw(20)<<min.valuesA[2]
	<<setw(16)<<min.valuesA[3]
	<<setw(16)<<min.valuesA[4]
	<<setw(16)<<min.valuesA[5]<<endl;*/
	switch(this->averagingMethod){
		case kMean: return pair(sum.valuesA, sum.realtime_ns);
		case kMin:  return pair(min.valuesA, min.realtime_ns);
		case kMax:  return pair(max.valuesA, max.realtime_ns);
		default: 	exit(1); // 待修复（Fixme）
	}
}

//=============================================================================
