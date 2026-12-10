//
//  ProbeLatency.cpp
//  AArch64-Explore
//
//  由 Maynard Handley 创建于 10/28/21。
//

#include <assert.h>
#include <algorithm>
#include <random>
#include <iostream>
#include <array>
//#include <utility>
//#include <ranges>

#include "General.h"
#include "Probes.h"
#include "m1cycles.h"
//=============================================================================

static auto const kFastMode=false;


const uint sizeofPtr         =  sizeof(void*);
const uint sizeofPtr4        =4*sizeof(void*);
const uint sizeofCacheLine64 =64_B;
//const uint sizeofCacheLine128=128_B;
//const uint sizeofCacheLine256=256_B;

const uint sizeofPage16K    =16_kiB;

const uint sizeofPage16K64  =16_kiB+64;
const uint sizeofPage8K64   = 8_kiB+64;
const uint sizeofPage32K64  =32_kiB+64;
const uint sizeofPage64K64  =64_kiB+64;
const uint sizeofPage128K64 =128_kiB+64;
const uint sizeofPage256K64 =256_kiB+64;
const uint sizeofPage512K64 =512_kiB+64;

/* 错误的定义！之前在遇到不理解的现象时，用于各种快速测试以观察行为是否会发生变化。

const uint sizeofPage16K64  =16_kiB+64*2;
const uint sizeofPage32K64  =16_kiB-64*3;
const uint sizeofPage64K64  =16_kiB+64*11;
const uint sizeofPage128K64 =16_kiB+64*9;
const uint sizeofPage256K64 =16_kiB+64*7;
const uint sizeofPage512K64 =16_kiB+64*5;
const uint sizeofPage8K64   =16_kiB+64*3;
*/

//我们将构造的各种节点类型。
// 当然，基础节点只是一个指向下一个节点的指针。不过在此基础上
//- 首先，我们需要添加填充（padding），以确保 nodeSize 等于一个指针、
//  一个缓存行（cache line）、一个页或任意目标大小。
//- 其次，对于少数特殊测试，我们希望节点在 "next" 指针之前或之后
//  带有负载（payload）。
//  我们通过一些技巧来实现这一点。
//  观察 payload0 和 payload1 数组是如何工作的。
//  当节点大小等于一个指针时，这两个数组的大小都为零（这在 C++ 中是合法的），
//  此时负载不存在且不占用空间。
// 在其他所有情况下，负载会占用一定空间（各占 8 字节），但结果仍
// 小于填充大小，因此它们会与 padding 重叠。

template <uint nodeSizeInB>
  struct Node{
	union{
		struct{
			uint64_t payload0[nodeSizeInB==sizeofPtr4];
			Node<nodeSizeInB>* next;
			uint64_t payload1[nodeSizeInB==sizeofPtr4];
		};
		std::byte padding[nodeSizeInB];
	};
};

struct Node0{
	uint64_t payload;
	Node0* next;
};
struct Node1{
	Node1* next;
	uint64_t payload;
};

uint64_t kZero=0;
uint64_t kOne=1;

//-----------------------------------------------------------------------------

static auto const kMaxDepthBytes   =kFastMode? 60_MiB: 1500_MiB;
static auto const kMaxNumNodes     =kMaxDepthBytes/sizeofPtr;
static int const kL1DepthTestBytes =8*128_kiB;
//待修复！！！改回 1M
static int  const kMinInnerCount   =kFastMode? 500_k: 10_M;

//仅用于某些专门测试，以确定同时可以有多少个
// 预取器（prefetcher）处于活动状态。
static int const kMaxNumHeads=32;
//static int const kNumHeads=16;

/*
对于不同的探测测试（probe），我们需要遍历一块内存区域，其大小因测试而异。
循环的主要度量指标是节点数量（numNodes），但报告数据的主要度量指标
则是该内存区域的长度（节点数量 * sizeof(node)）。
我们还需要计算遍历这些节点所需的循环次数，使其耗时相较于性能计数器
（perf counters）的初始化开销足够长；同时还必须确保最终所有报告的
数据点（即 节点数量 * sizeof(node)）都保持一致，以便在图表中对齐。

为解决这些问题，我们定义了一个基准数组，按从小到大的顺序保存所有
感兴趣的深度（内存区域大小），以及对应于该 numNodes 的合适循环
重复次数（innerCount）。之后，针对每个具体测试，我们从该数组中
提取覆盖其目标深度的子数组。
*/

//关键的拐点（cross-over points）大小：
static auto InterestingSizesA=std::to_array({
 //0_kiB,
 64_kiB,
	128_kiB,	//L1 容量
160_kiB,
//256_kiB,
//320_kiB,
//512_kiB,
//1024_kiB,
	2_MiB,		//由 L1 TLB 覆盖
	3_MiB,		//L2 内部区域
	7512_kiB,	//L2 外部区域
	16_MiB,		//由 L2 TLB 覆盖
	23512_kiB,	//SLC+L2（假设 SLC 为 16MiB）
	48_MiB,		//由 L2C TLB 覆盖
51200_kiB,		//由 L2C TLB 覆盖
51600_kiB,		//由 L2C TLB 覆盖
	256_MiB,	//由 ?页表遍历缓存（pagewalker cache）? 覆盖
	1024_MiB,	//我们要测试的最大深度
});
#define PUSH(val)														\
	{auto ic=max<int>(1, kMinInnerCount/val);							\
	this->push_back( pair(val,ic) );}
struct BaseDepthsVector:vector< pair<size_t, uint64_t> >{
	BaseDepthsVector(){
		uint64_t low =16*sizeofPtr;

		for(auto high:InterestingSizesA){
			auto lowP=low  *9/8;
			auto highM=high*7/8;
			auto p0=lowP+1*(highM-lowP)/4,
				 p1=lowP+2*(highM-lowP)/4,
				 p2=lowP+3*(highM-lowP)/4;

			PUSH(low);
			PUSH(lowP);
			PUSH(p0); PUSH(p1); PUSH(p2);
			PUSH(highM);
			
			low=high;
		}; 	PUSH(low);
		sort( this->begin(), this->end() );
		auto b=unique( this->begin(), this->end() );
		this->erase(b, this->end() );
	};
};
static BaseDepthsVector baseDepthsV;
//.............................................................................

/*
任何具体测试的深度都可以是可变的。
对于某些测试，我们只需要单一深度或小范围深度；
而对于另一些测试，我们需要大范围的深度，并且由于这些结果要与其他测试
画在同一张图表上，我们希望各组大小彼此可比。
我们使用下面的机制将近似的深度范围转换为标准化的数据点。
基本规则如下：
- 如果范围以负数开头，表示这是一个“小范围”，我们只需在该范围内
  等步长地生成 8 个算术阶梯点。如果范围是单点（low==high），这也可用于
  将同一测试重复 8 次。
- 如果范围是单点（low==high），则按原样接受。
- 否则，将该范围匹配到上面构造的 BaseDepths 向量中，使其既能覆盖
  大范围，又能在关键拐点附近保持最理想的采样密度。
*/
/*
遍历所有这些不同排列组合可能会花费很长时间，因此我们希望尽量减少
所需的迭代次数。
ic（inner count，内层计数）是指在两次调用性能监控器之间重复执行循环的次数。
我们希望启动和停止性能计数器之间的周期数至少达到百万级；如果远低于该值，
就会开始明显受性能监控器调用开销的影响。

这解释了相对于 kMinInnerCount 进行的第一次除法。
接下来，随着每次迭代耗时变长，我们可以减少迭代次数；
我们通过 log2() 因子来实现这一点——虽然这算不上对单次加载耗时随深度
增长的完美缩放，但作为一点优化已经足够好。

最后一个调整是：几乎所有的运行时间都消耗在超大深度的极度随机情况中。
但在完全随机的情况下，我们甚至不需要哪怕一次遍历完链表中的每一个指针！
只要指针在整个深度范围内是均匀分布的，我们就可以将加载次数截断在某个
合理的值（例如 1_M），仍然能得到准确的结果。
*/
struct NumNodesVector:vector< pair<size_t, int> >{
	size_t nodeSizeInB;

	NumNodesVector(int lowerNumNodes, size_t upperNumNodes,
	  size_t nodeSizeInB):
	  nodeSizeInB(nodeSizeInB){
		if(lowerNumNodes<0){
			lowerNumNodes=-lowerNumNodes;
			int const kNumSteps=8;
			size_t step=(upperNumNodes-lowerNumNodes)/kNumSteps;
			for(int i=0; i<=kNumSteps; i++){
				PUSH(lowerNumNodes);
				lowerNumNodes+=step;
			}
		}else if(lowerNumNodes==upperNumNodes){
			PUSH(lowerNumNodes);
		}else{
			auto lowerSize=lowerNumNodes*nodeSizeInB,
				 upperSize=upperNumNodes*nodeSizeInB;
			
			//首先复制出符合条件的 *深度大小（depth sizes）*
			std::copy_if( baseDepthsV.begin(), baseDepthsV.end(),
			  std::back_inserter(*this),
				[=](auto depth_ic){return
				  depth_ic.first>=lowerSize && depth_ic.first<=upperSize;
			});

			//接着将深度大小（以及 innerCount）重新缩放为 numNodes
			auto lb=log2(nodeSizeInB);
			for(auto& nodes_ic:*this){
				nodes_ic.first /=nodeSizeInB;
				nodes_ic.second*=nodeSizeInB;
				if(nodes_ic.second>lb)nodes_ic.second/=lb;
			}
		}
		sort( this->begin(), this->end() );
		auto b=unique( this->begin(), this->end() );
		this->erase(b, this->end() );
	};
};
typedef vector<size_t> DepthVector;

//-----------------------------------------------------------------------------

//下面是我们将使用的各种探测类型。
//它们定义了链表在内存中的布局方式。
enum TraversalPattern {
	kLinearIncreasing,
	kLinearDecreasing,
	kLinearIncreasing2, kLinearIncreasing4,
	kLinearIncreasing8, kLinearIncreasing16,
	kLinearIncreasing2M,kLinearIncreasing4M,
	kLinearIncreasing8M,kLinearIncreasing16M,
	kSameRandomInBox_IncreasingBox,
	kDiftRandomInBox_IncreasingBox,
	kRandomInBox_RandomBox,
	kIncreasingInBox_RandomBox,
	
//	kRandomInBox_RandomBox_Dual,
//	kRandomInBox_RandomBox_Even,

	kRandomTLBOffset, kRandomTLBOffsetLineAligned, kRandomTLBOffsetPermuted,
	kFullRandom
};
//.............................................................................

#define CLAMP_NUMNODES()													\
	if(numNodes>1_M){numNodes=1_M;}
template <class node_t>
  struct PerformLatencyStruct{

	node_t nodes[kMaxNumNodes];
	size_t depth, numNodes;

	node_t listHeads[kMaxNumHeads];

	void ConvertIndexVectorToList(vector<uint> indicesT){
		auto node=nodes;
		for(auto j=1; j<indicesT.size(); j++){
			auto ix=indicesT[j];
			auto next=&nodes[ix];
			node->next=next;
			node=next;
		}
	}

	PerformLatencyStruct(size_t numNodes,
	  TraversalPattern traversalPattern=kLinearIncreasing,
	    size_t boxBytes=sizeofPage16K){
	    
	    this->depth=numNodes*sizeof(node_t);
		
		//内存占用与访问特征完全取决于节点链接关系的构建方式。
		switch(traversalPattern){
		case kLinearIncreasing:
			for(auto i=0; i<numNodes-1; i++){
				nodes[i].next=&nodes[i+1];
			};
			nodes[numNodes-1].next=&nodes[0];
			break;

		case kLinearIncreasing2:
		case kLinearIncreasing4:
		case kLinearIncreasing8:
		case kLinearIncreasing16:
		{
			auto kNumHeads=2<<(traversalPattern-kLinearIncreasing2);
			auto nodes=this->nodes;
			numNodes/=kNumHeads;
			for(auto j=0; j<kNumHeads; j++){

				for(auto i=0; i<numNodes-1; i++){
					nodes[i].next=&nodes[i+1];
				};
				nodes[numNodes-1].next=&nodes[0];

			listHeads[j].next=&nodes[0];
			//我们加上 (j+1) 的平方使每条链表相对其他链表产生偏移，
			// 从而避免链表之间的距离成为固定步长（constant stride）。
			nodes+=numNodes+(j+1)*(j+1);
			}
			}break;

		case kLinearIncreasing2M:
		case kLinearIncreasing4M:
		case kLinearIncreasing8M:
		case kLinearIncreasing16M:
		{
//这种写法在语言规范层面对 % 运算符如何处理负数的细节极其脆弱！
// 不过在我目前使用的这个 Clang 版本上可以正常工作。
#define REMAP(ix, step)(												\
	step>0? ((ix)*step) %numNodes: numNodes- ((ix)*-step) %numNodes)
			auto kNumHeads=2<<(traversalPattern-kLinearIncreasing2M);
			auto nodes=this->nodes;
			numNodes/=kNumHeads;
			int step=1;
			for(auto j=0; j<kNumHeads; j++){

				for(auto i=0; i<numNodes-1; i++){
auto ix =REMAP(i  , step);
auto ix1=REMAP(i+1, step);
					nodes[ix].next=&nodes[ix1];
				};
				nodes[REMAP(numNodes-1, step)].next=&nodes[REMAP(0, step)];

			listHeads[j].next=&nodes[REMAP(0, step)];
			//我们加上 (j+1) 的平方使每条链表相对其他链表产生偏移，
			// 从而避免链表之间的距离成为固定步长（constant stride）。
			nodes+=numNodes+(j+1)*(j+1);
			step=-(step+4);
			}
			}break;

		case kLinearDecreasing:
			for(auto i=numNodes-1; i>0; i--){
				nodes[i].next=&nodes[i-1];
			};
			nodes[0].next=&nodes[numNodes-1];
			break;
		
		//.....................................................................
/*
			下面的这些变体用于测试不同类型的预取器：它们将节点收集到
			一个个“盒子（box）”中，在移动到下一个盒子之前先遍历完当前盒子内的
			所有节点。例如，如果盒子的大小是一页，这就会将一次性的 TLB 查找开销
			均摊到该页内的所有节点上。在每个盒子中使用相同的随机模式还是不同的
			随机模式，也会被某些预取器识别并利用。
			
			为了简单起见（使代码和分析更简洁，同时不改变任何重要结论），
			我们对代码施加了以下约束：
			- 拒绝各种病态情况（例如节点数量不足以填满一个盒子）；
			- 将节点总数向下取整为盒子数量的整数倍。
			这些约束不应影响任何结果，但能让代码更简洁，从而更易于修改。

			我们没有直接使用打乱后的向量，而是增加了一层间接寻址：
			先将打乱后的向量复制到一个索引数组（名为 indicesT）中，
			经过所有复制与构造后，最终得到一个类似这样的向量，表示 0 指向 134、
			134 指向 67……最后指回 0：
			[0 134 67 23 ... 0]
			然后，我们以一种直观的方式将其转换为节点序列。
			这在许多小细节上简化了代码，使结构更加清晰，而不至于淹没在
			诸如如何处理从一个盒子到下一个盒子的节点衔接等琐碎细节中。
			
			我们有三个索引数组：
			indices [] 是在一个盒子内部经过打乱的偏移值数组
			indicesB[] 是盒子偏移量（boxOffsets）数组
			indicesT[] 是“总（total）”索引数组，将盒子内的打乱顺序与
					   盒子偏移量组合在一起

			下面写出了四个版本（其中还保留了一些有时并不相关的已注释行，
			以展示各个版本之间的共性）。
*/
		case kSameRandomInBox_IncreasingBox:{
			auto boxNodes=boxBytes/sizeof(node_t);
			auto numBoxes=numNodes/boxNodes;
			assert(boxNodes>0);
			assert(numBoxes>0);
			numNodes=numBoxes*boxNodes; //丢弃 numNodes%boxNodes 个多余节点
			vector<uint> indicesT(numNodes, 0);

			//线性填充 boxOffsets 数组
			vector<uint> indicesB(numBoxes);
			std::generate( indicesB.begin(), indicesB.end(),
			  [=,n=-boxNodes]()mutable{
				return n+=boxNodes;});

			//创建 0..boxNodes-1 的索引向量，然后打乱 1..boxNodes-1
			std::mt19937 ran32;
			std::vector<uint> indices(boxNodes);
			auto indicesBegin=indices.begin(),
				 indicesBegin1=indicesBegin+1,
				 indicesEnd=indices.end();
			std::generate( indicesBegin, indicesEnd,
			  [n=0]()mutable{
				  return n++;});

			std::shuffle(indicesBegin1, indicesEnd, ran32);

			//填充 indicesT 向量。
			auto indicesT0=&indicesT[0];
			for(auto i=0; i<numBoxes; i++){
				//std::shuffle(indicesBegin1, indicesEnd, ran32);
	
				auto boxOffset=indicesB[i];
				for(auto j=0; j<boxNodes; j++){
					*indicesT0++=indices[j]+boxOffset;
				}
			}
			//将最后一个节点回绕连接到链表头部。
			indicesT.push_back(0);
			ConvertIndexVectorToList(indicesT);
			}break;

		case kDiftRandomInBox_IncreasingBox:{
			auto boxNodes=boxBytes/sizeof(node_t);
			auto numBoxes=numNodes/boxNodes;
			assert(boxNodes>0);
			assert(numBoxes>0);
			numNodes=numBoxes*boxNodes; //丢弃 numNodes%boxNodes 个多余节点
			vector<uint> indicesT(numNodes, 0);

			//线性填充 boxOffsets 数组
			vector<uint> indicesB(numBoxes);
			std::generate( indicesB.begin(), indicesB.end(),
			  [=,n=-boxNodes]()mutable{
				return n+=boxNodes;});

			//创建 0..boxNodes-1 的索引向量，然后打乱 1..boxNodes-1
			std::mt19937 ran32;
			std::vector<uint> indices(boxNodes);
			auto indicesBegin=indices.begin(),
				 indicesBegin1=indicesBegin+1,
				 indicesEnd=indices.end();
			std::generate( indicesBegin, indicesEnd,
			  [n=0]()mutable{
			    return n++;});

			//std::shuffle(indicesBegin1, indicesEnd, ran32);

			//填充 indicesT 向量。
			auto indicesT0=&indicesT[0];
			for(auto i=0; i<numBoxes; i++){
				std::shuffle(indicesBegin1, indicesEnd, ran32);

				auto boxOffset =indicesB[i];
				for(auto j=0; j<boxNodes; j++){
					*indicesT0++=indices[j]+boxOffset;
				}
			}
			//将最后一个节点回绕连接到链表头部。
			indicesT.push_back(0);
			ConvertIndexVectorToList(indicesT);
			}break;

		case kRandomInBox_RandomBox:{
			auto boxNodes=boxBytes/sizeof(node_t);
			auto numBoxes=numNodes/boxNodes;
			assert(boxNodes>0);
			assert(numBoxes>0);
			numNodes=numBoxes*boxNodes; //丢弃 numNodes%boxNodes 个多余节点
			vector<uint> indicesT(numNodes, 0);
			
			//线性填充 boxOffsets 数组
			vector<uint> indicesB(numBoxes);
			std::generate( indicesB.begin(), indicesB.end(),
			  [=,n=-boxNodes]()mutable{
				return n+=boxNodes;});

			//创建 0..boxNodes-1 的索引向量，然后打乱 1..boxNodes-1
			std::mt19937 ran32;
			std::vector<uint> indices(boxNodes);
			auto indicesBegin=indices.begin(),
				 indicesBegin1=indicesBegin+1,
				 indicesEnd=indices.end();
			std::generate( indicesBegin, indicesEnd,
			  [n=0]()mutable{
			    return n++;});

			//std::shuffle(indices.begin(), indices.end(), ran32);
		
			//随机打乱 1..numBoxes-1 的盒子偏移量
			auto indicesBBegin=indicesB.begin(),
				 indicesBBegin1=indicesBBegin+1,
				 indicesBEnd=indicesB.end();
			std::shuffle(indicesBBegin1, indicesBEnd, ran32);

			//填充 indicesT 向量。
			auto indicesT0=&indicesT[0];
			for(auto i=0; i<numBoxes; i++){
				std::shuffle(indicesBegin1, indicesEnd, ran32);

				auto boxOffset=indicesB[i];
				for(auto j=0; j<boxNodes; j++){
					*indicesT0++=indices[j]+boxOffset;
				}
			}
			//将最后一个节点回绕连接到链表头部。
			indicesT.push_back(0);
			ConvertIndexVectorToList(indicesT);
			CLAMP_NUMNODES();
			}break;

		case kIncreasingInBox_RandomBox:{
			auto boxNodes=boxBytes/sizeof(node_t);
			auto numBoxes=numNodes/boxNodes;
			assert(boxNodes>0);
			assert(numBoxes>0);
			numNodes=numBoxes*boxNodes; //丢弃 numNodes%boxNodes 个多余节点
			vector<uint> indicesT(numNodes, 0);
			
			//线性填充 boxOffsets 数组
			vector<uint> indicesB(numBoxes);
			std::generate( indicesB.begin(), indicesB.end(),
			  [=,n=-boxNodes]()mutable{
				return n+=boxNodes;});

			//创建 0..boxNodes-1 的索引向量
			std::mt19937 ran32;
			std::vector<uint> indices(boxNodes);
			auto indicesBegin=indices.begin(),
				 //indicesBegin1=indicesBegin+1,
				 indicesEnd=indices.end();
			std::generate( indicesBegin, indicesEnd,
			  [n=0]()mutable{
			    return n++;});

			//std::shuffle(indices.begin(), indices.end(), ran32);
		
			//随机打乱 1..numBoxes-1 的盒子偏移量
			auto indicesBBegin=indicesB.begin(),
				 indicesBBegin1=indicesBBegin+1,
				 indicesBEnd=indicesB.end();
			std::shuffle(indicesBBegin1, indicesBEnd, ran32);

			//填充 indicesT 向量。
			auto indicesT0=&indicesT[0];
			for(auto i=0; i<numBoxes; i++){
				//std::shuffle(indicesBegin1, indicesEnd, ran32);

				auto boxOffset=indicesB[i];
				for(auto j=0; j<boxNodes; j++){
					*indicesT0++=indices[j]+boxOffset;
				}
			}
			//将最后一个节点回绕连接到链表头部。
			indicesT.push_back(0);
			ConvertIndexVectorToList(indicesT);
			CLAMP_NUMNODES();
			}break;
/*
		case kRandomInBox_RandomBox_Dual:{
			auto boxNodes=boxBytes/sizeof(node_t);
			auto numBoxes=numNodes/boxNodes;
			assert(boxNodes>0);
			assert(numBoxes>0);
			numNodes=numBoxes*boxNodes; //丢弃 numNodes%boxNodes 个多余节点
			vector<uint> indicesT(numNodes, 0);
			
			//线性填充 boxOffsets 数组
			vector<uint> indicesB(numBoxes);
			std::generate( indicesB.begin(), indicesB.end(),
			  [=,n=-boxNodes]()mutable{
				return n+=boxNodes;});

			//创建 0..boxNodes-1 的索引向量，然后打乱 1..boxNodes-1
			std::mt19937 ran32;
			std::vector<uint> indices(boxNodes);
			auto indicesBegin=indices.begin(),
				 indicesBegin1=indicesBegin+1,
				 indicesEnd=indices.end();
			std::generate( indicesBegin, indicesEnd,
			  [n=0]()mutable{
			    return n++;});

			//std::shuffle(indices.begin(), indices.end(), ran32);
		
			//随机打乱 1..numBoxes-1 的盒子偏移量
			auto indicesBBegin=indicesB.begin(),
				 indicesBBegin1=indicesBBegin+1,
				 indicesBEnd=indicesB.end();
			std::shuffle(indicesBBegin1, indicesBEnd, ran32);

			//填充 indicesT 向量。
			auto indicesT0=&indicesT[0];
			for(auto i=0; i<numBoxes; i++){
				std::shuffle(indicesBegin1, indicesEnd, ran32);

				std::stable_sort(indicesBegin1, indicesEnd,
				  [](uint a, uint b){bool
					earlier= (a%2==0)&&(b%2==1); return earlier;
				});

				auto boxOffset=indicesB[i];
				auto indicesTB=indicesT0+boxOffset;

				for(auto j=0; j<boxNodes; j++){
					indicesTB[j]=indices[j]+boxOffset;
				}
			}
			//将最后一个节点回绕连接到链表头部。
			indicesT.push_back(0);
			ConvertIndexVectorToList(indicesT);
			CLAMP_NUMNODES();
			}break;

//创建一个盒内线性、盒间随机的模式
//也许这能帮助确认是否存在行对（line pair）或四行（line quad）预取模式？


		case kRandomInBox_RandomBox_Even:{
			auto kScale=64/sizeof(node_t);
			auto boxNodes=boxBytes/sizeof(node_t);
			auto numBoxes=numNodes/boxNodes;
			assert(boxNodes>0);
			assert(numBoxes>0);
			numNodes=numBoxes*boxNodes; //丢弃 numNodes%boxNodes 个多余节点
			vector<uint> indicesT(numNodes, 0);
			
			//线性填充 boxOffsets 数组
			vector<uint> indicesB(numBoxes);
			std::generate( indicesB.begin(), indicesB.end(),
			  [=,n=-boxNodes]()mutable{
				return n+=boxNodes;});

			//创建 0..boxNodes-1 的索引向量，然后打乱 1..boxNodes-1
			std::mt19937 ran32;
			std::vector<uint> indices(boxNodes);
			auto indicesBegin=indices.begin(),
				 indicesBegin1=indicesBegin+1,
				 indicesEnd=indices.end();
			std::generate( indicesBegin, indicesEnd,
			  [n=0]()mutable{
			    return n++;});

			//std::shuffle(indices.begin(), indices.end(), ran32);
		
			//随机打乱 1..numBoxes-1 的盒子偏移量
			auto indicesBBegin=indicesB.begin(),
				 indicesBBegin1=indicesBBegin+1,
				 indicesBEnd=indicesB.end();
			std::shuffle(indicesBBegin1, indicesBEnd, ran32);

			//填充 indicesT 向量。
boxNodes/=kScale;
numNodes/=kScale; //因为我们只访问偶数节点。
//^^^ 这样写对吗？？？

			auto indicesT0=&indicesT[0];
			for(auto i=0; i<numBoxes; i++){
				std::shuffle(indicesBegin1, indicesEnd, ran32);

				auto evenIndices(indices);
				std::erase_if(evenIndices,
				  [=](uint a){bool
					keep=(a%kScale==0); return !keep;
				});

				auto boxOffset=indicesB[i];
				auto indicesTB=indicesT0+boxOffset;

				for(auto j=0; j<boxNodes; j++){
					indicesTB[j]=evenIndices[j]+boxOffset;
				}
			}
			//将最后一个节点回绕连接到链表头部。
			indicesT.push_back(0);
			ConvertIndexVectorToList(indicesT);
			CLAMP_NUMNODES();
			}break;
*/
		//.....................................................................
/*
		下面这些变体都会在页对齐地址的基础上添加一个偏移量，这样我们就能
		遍历一大片区域（以测试 TLB 特性），同时避免所有加载操作都落入 L1D 的
		同一个组（set）中而受限于 L1D 组相联度（associativity）。
		
		第一个变体只是把地址放到页内的任意位置。
		理论上这可能导致某些组溢出等情况，但这也更贴近许多真实代码的行为。
		第二个变体屏蔽掉随机偏移量的低位，从而在各组之间随机分布，
		但始终对齐到缓存行（cache line）起始位置。
		第三个变体在页内不使用随机偏移，而是使用全排列（permuted）偏移，
		这样就不会出现组溢出的问题（至少在 L1D 被完全填满之前不会）。
*/
		case kRandomTLBOffset:{
			//强制在页内使用随机偏移。
			//用于在不给缓存组相联度造成压力的情况下测试 TLB 的线性访问。
			std::mt19937 ran32;
			std::uniform_int_distribution<int> distribution(0,sizeof(node_t)/sizeofPtr);

			auto   i=0;
			void** node=reinterpret_cast<void**>(&nodes[0]);
			void** next;
			for(; i<numNodes-1; i++){
				//在下一页的基地址上添加一个随机偏移。
				auto offset=distribution(ran32);
				next=reinterpret_cast<void**>( &nodes[i+1]) +offset;
				*node=next;
				node=next;
			};
			*node=&nodes[0];
			}break;

		case kRandomTLBOffsetLineAligned:{
			//强制在页内使用随机偏移。
			//用于在不给缓存组相联度造成压力的情况下测试 TLB 的线性访问。
			std::mt19937 ran32;
			std::uniform_int_distribution<int> distribution(0,sizeof(node_t)/sizeofPtr);

			auto   i=0;
			void** node=reinterpret_cast<void**>(&nodes[0]);
			void** next;
			for(; i<numNodes-1; i++){
				//在下一页的基地址上添加一个随机偏移。
				auto offset=distribution(ran32);
					//64B 缓存行占用 6 位地址，可容纳 8 个指针，
					// 因此屏蔽低 3 位。
					const auto kMask=(-1L)<<3;
					offset=offset&kMask;
//为什么要做这个掩码操作？
				next=reinterpret_cast<void**>( &nodes[i+1]) +offset;
				*node=next;
				node=next;
			};
			*node=&nodes[0];
			}break;

		case kRandomTLBOffsetPermuted:{
			//强制在页内使用随机偏移。
			//用于在不给缓存组相联度造成压力的情况下测试 TLB 的线性访问。
			std::mt19937 ran32;
			uint kNumOffsets=sizeof(node_t)/sizeofPtr;
			std::vector<uint64_t> offsets(kNumOffsets);
			std::generate( offsets.begin(), offsets.end(),
			  [n=0]()mutable{
			    return n++;});
			std::shuffle(offsets.begin(), offsets.end(), ran32);

			auto   i=0;
			void** node=reinterpret_cast<void**>(&nodes[0]);
			void** next;
			for(; i<numNodes-1; i++){
				//在下一页的基地址上添加一个随机偏移。
				auto offset=offsets[i%kNumOffsets];
					//64B 缓存行占用 6 位地址，可容纳 8 个指针，
					// 因此屏蔽低 3 位。
					const auto kMask=(-1)<<3;
					offset=offset&kMask;
//为什么要做这个掩码操作？
				next=reinterpret_cast<void**>( &nodes[i+1]) +offset;
				*node=next;
				node=next;
			};
			*node=&nodes[0];
			}break;
		//.....................................................................

		case kFullRandom:{
			//生成 1..numNodes-1 索引的随机排列；
			std::mt19937 ran32;
			std::vector<uint64_t> indices(numNodes-1);
			std::generate( indices.begin(), indices.end(),
			  [n=1]()mutable{
			  	return n++;});
			std::shuffle(indices.begin(), indices.end(), ran32);

			uint64_t ix=0, nix=0;
			//遍历所有节点
			for(auto j=0; j<numNodes-1; j++){
				nix=indices[j];
				nodes[ix].next=&nodes[nix];
				ix =nix;
			}
			nodes[ix].next=&nodes[0];
			CLAMP_NUMNODES();
			}break;

		default:
			exit(1);
		};
	
	this->numNodes=numNodes;
	};

	//.........................................................................

	void TestTraversal(size_t numOps){
		auto head=this->nodes;
		while(numOps--){head=head->next;}
		NO_OPTIMIZE(head==NULL);
	}

	void TestTraversal2(size_t numOps){
		auto head0=&this->listHeads[0];
		auto head1=&this->listHeads[1];
		while(numOps--){
			head0=head0->next;
			head1=head1->next;
		}
		NO_OPTIMIZE(head0==NULL);
		NO_OPTIMIZE(head1==NULL);
	}
	void TestTraversal4(size_t numOps){
		auto head0=&this->listHeads[0];
		auto head1=&this->listHeads[1];
		auto head2=&this->listHeads[2];
		auto head3=&this->listHeads[3];
		while(numOps--){
			head0=head0->next;
			head1=head1->next;
			head2=head2->next;
			head3=head3->next;
		}
		NO_OPTIMIZE(head0==NULL);
		NO_OPTIMIZE(head1==NULL);
		NO_OPTIMIZE(head2==NULL);
		NO_OPTIMIZE(head3==NULL);
	}
	void TestTraversal8(size_t numOps){
		auto head0=&this->listHeads[0];
		auto head1=&this->listHeads[1];
		auto head2=&this->listHeads[2];
		auto head3=&this->listHeads[3];
		auto head4=&this->listHeads[4];
		auto head5=&this->listHeads[5];
		auto head6=&this->listHeads[6];
		auto head7=&this->listHeads[7];
		while(numOps--){
			head0=head0->next;
			head1=head1->next;
			head2=head2->next;
			head3=head3->next;
			head4=head4->next;
			head5=head5->next;
			head6=head6->next;
			head7=head7->next;
		}
		NO_OPTIMIZE(head0==NULL);
		NO_OPTIMIZE(head1==NULL);
		NO_OPTIMIZE(head2==NULL);
		NO_OPTIMIZE(head3==NULL);
		NO_OPTIMIZE(head4==NULL);
		NO_OPTIMIZE(head5==NULL);
		NO_OPTIMIZE(head6==NULL);
		NO_OPTIMIZE(head7==NULL);
	}
	void TestTraversal16(size_t numOps){
		auto head0=&this->listHeads[0];
		auto head1=&this->listHeads[1];
		auto head2=&this->listHeads[2];
		auto head3=&this->listHeads[3];
		auto head4=&this->listHeads[4];
		auto head5=&this->listHeads[5];
		auto head6=&this->listHeads[6];
		auto head7=&this->listHeads[7];

		auto head8=&this->listHeads[8];
		auto head9=&this->listHeads[9];
		auto head10=&this->listHeads[10];
		auto head11=&this->listHeads[11];
		auto head12=&this->listHeads[12];
		auto head13=&this->listHeads[13];
		auto head14=&this->listHeads[14];
		auto head15=&this->listHeads[15];
		while(numOps--){
			head0=head0->next;
			head1=head1->next;
			head2=head2->next;
			head3=head3->next;
			head4=head4->next;
			head5=head5->next;
			head6=head6->next;
			head7=head7->next;

			head8=head8->next;
			head9=head9->next;
			head10=head10->next;
			head11=head11->next;
			head12=head12->next;
			head13=head13->next;
			head14=head14->next;
			head15=head15->next;
		}
		NO_OPTIMIZE(head0==NULL);
		NO_OPTIMIZE(head1==NULL);
		NO_OPTIMIZE(head2==NULL);
		NO_OPTIMIZE(head3==NULL);
		NO_OPTIMIZE(head4==NULL);
		NO_OPTIMIZE(head5==NULL);
		NO_OPTIMIZE(head6==NULL);
		NO_OPTIMIZE(head7==NULL);

		NO_OPTIMIZE(head8==NULL);
		NO_OPTIMIZE(head9==NULL);
		NO_OPTIMIZE(head10==NULL);
		NO_OPTIMIZE(head11==NULL);
		NO_OPTIMIZE(head12==NULL);
		NO_OPTIMIZE(head13==NULL);
		NO_OPTIMIZE(head14==NULL);
		NO_OPTIMIZE(head15==NULL);
	}

	void TestTraversal_Add(size_t numOps){
		auto head=this->nodes;
		while(numOps--){
			head=head->next;
			auto headX=(uint64_t)head;
			headX+=kZero;
			head=(node_t*)headX;
		}
		NO_OPTIMIZE(head==NULL);
	}
	void TestTraversal_Div(size_t numOps){
		auto head=this->nodes;
		while(numOps--){
			head=head->next;
			auto headX=(uint64_t)head;
			headX/=kOne;
			head=(node_t*)headX;
		}
		NO_OPTIMIZE(head==NULL);
	}
	
	void TestReduction0(size_t numOps){
		auto head=this->nodes;
		uint64_t dummy=0;
		while(numOps--){dummy+=head->payload0[0]; head=head->next;}
		NO_OPTIMIZE(head==NULL);
		NO_OPTIMIZE(dummy==1);
	}
	void TestReduction1(size_t numOps){
		auto head=this->nodes;
		uint64_t dummy=0;
		while(numOps--){dummy+=head->payload1[0]; head=head->next;}
		NO_OPTIMIZE(head==NULL);
		NO_OPTIMIZE(dummy==1);
	}
};
//=============================================================================

/*
我写这个文件是为了做一次实验：使用模板参数来指定可变大小节点（Node）的尺寸。
这次实验只算部分成功；模板确实让编写大量重复代码变得容易，但也暴露出一些
糟糕的局限性，下面只能借助宏（macro）来部分缓解。

最明显的问题是：没有办法“循环遍历”一种模板形式，从而将不同的大小
（或不同的类型）填入模板参数中。
（我们在带宽测试中也遇到了完全相同的问题：无法遍历模板化的数组大小，
只能用同样的方式——靠“宏魔法”来解决……）

这进一步导致无法（在不发疯的前提下）从这些模板构造出变体对象数组。
例如，我无法创建一个数组来存放下面各种不同模板实例化的 TestData 结构，
从而方便地遍历该数组。

如果你坚持认为模板就对应着完全不同的类型，那么我想做的事情显然显得古怪
而不自然。但结合我当前的上下文来看，把所有不同大小的 Node（以及它们衍生出的
TestData 等）视为同一“类事物”并希望把它们放进同一个数组里，并不是什么疯狂的需求。

如果能重来一次，我可能会基于一组宏之类的机制来构建这些可变大小节点的通用框架。
真遗憾，C++ 发展了 30 年，至今仍没有比 1970 年代 C 预处理器更好的方案，
但现实就是如此。

算了，也许 C++30 会解决吧。

第二个有趣的后果是：鉴于我在模板上用得太狂野了（对应着许许多多不同节点大小
的变体！），这个文件的编译时间长得令人抓狂……
*/

#define PLS PerformLatencyStruct< Node<nodeSizeInB> >
template <uint nodeSizeInB>
  using testMemberFn=void (PLS::*) (size_t arrayLength);
  
template <uint nodeSizeInB>
  struct TestData{
	testMemberFn<nodeSizeInB> fn;
	string			 name;
	TraversalPattern traversalPattern;
	int			 	 lowerNumNodes, upperNumNodes, boxSizeInB;
	
	TestData(testMemberFn<nodeSizeInB> fn, string name,
	  TraversalPattern traversalPattern,
	  int lowerNumNodes=16, uint upperNumNodes=kMaxDepthBytes/nodeSizeInB,
//	  uint boxSizeInB=sizeofPage16K):
	  uint boxSizeInB=15000):
	    fn(fn),name(name),traversalPattern(traversalPattern),
	    lowerNumNodes(lowerNumNodes),upperNumNodes(upperNumNodes),
	    boxSizeInB(boxSizeInB){;};
};

#pragma mark - 测试参数
//-----------------------------------------------------------------------------
//小节点 —— 基准测试与缓存测试：kLatency8B_Probe
#define sz sizeofPtr
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sizeofPtr> > tests1={
/* 下面这组临时拼凑的快速测试用于探测步长预取器（stride prefetcher）
在面对多条访存流（有时步长还会变化）时的表现。
未来可以从多方面加以整理，以揭示更多微架构信息。

  {&PLSX::TestTraversal2, "Linear IncreasingM 2x", kLinearIncreasing2M,
    64},
  {&PLSX::TestTraversal4, "Linear IncreasingM 4x", kLinearIncreasing4M,
    64},
  {&PLSX::TestTraversal8, "Linear IncreasingM 8x", kLinearIncreasing8M,
    64},
  {&PLSX::TestTraversal16, "Linear IncreasingM 16x", kLinearIncreasing16M,
    64},

  {&PLSX::TestTraversal2, "Linear Increasing 2x", kLinearIncreasing2,
    64},
  {&PLSX::TestTraversal4, "Linear Increasing 4x", kLinearIncreasing4,
    64},
  {&PLSX::TestTraversal8, "Linear Increasing 8x", kLinearIncreasing8,
    64},
  {&PLSX::TestTraversal16, "Linear Increasing 16x", kLinearIncreasing16,
    64},
*/
  {&PLSX::TestTraversal, "Linear Increasing", kLinearIncreasing,
    64},
  {&PLSX::TestTraversal, "Linear Decreasing", kLinearDecreasing,
    64},



  {&PLSX::TestTraversal, "SameRandomInBox IncreasingBox", kSameRandomInBox_IncreasingBox,
    sizeofPage16K/sz},
  {&PLSX::TestTraversal, "DiftRandomInBox IncreasingBox", kDiftRandomInBox_IncreasingBox,
    sizeofPage16K/sz},
  {&PLSX::TestTraversal, "DiftRandomInBox RandomBox", kRandomInBox_RandomBox,
    sizeofPage16K/sizeofPtr},

  {&PLSX::TestTraversal, "FullRandom", kFullRandom,
    16}, //kMaxDepthBytes/sz},

  {&PLSX::TestTraversal_Add, "Linear Increasing +Add", kLinearIncreasing,
     16, kL1DepthTestBytes/sz},
  {&PLSX::TestTraversal_Div, "Linear Increasing +Div", kLinearIncreasing,
     16, kL1DepthTestBytes/sz},
  {&PLSX::TestTraversal_Div, "SameRandomInBox IncreasingBox +Div", kSameRandomInBox_IncreasingBox,
     sizeofPage16K/sz, kL1DepthTestBytes/sz},
};
#undef sz
#undef PLSX

#define sz sizeofPtr4
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests4={
	{&PLSX::TestReduction1, "Test Reduction - Ptr first", kLinearIncreasing,
	    16, kL1DepthTestBytes/sz},
	{&PLSX::TestReduction0, "Test Reduction - Payload first", kLinearIncreasing,
	    16, kL1DepthTestBytes/sz},
};
#undef sz
#undef PLSX

//.............................................................................
//测试线性预取器：kLatencyStride_Probe

#define sz 63
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests63P={
  {&PLSX::TestTraversal, "63B Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "63B Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz 64
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests64P={
  {&PLSX::TestTraversal, "64B Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "64B Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz 65
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests65P={
  {&PLSX::TestTraversal, "65B Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "65B Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz 120
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests120P={
  {&PLSX::TestTraversal, "120B Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "120B Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz 121
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests121P={
  {&PLSX::TestTraversal, "121B Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "121B Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz 127
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests127P={
  {&PLSX::TestTraversal, "127B Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "127B Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz 128
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests128P={
  {&PLSX::TestTraversal, "128B Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "128B Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz 136
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests136P={
  {&PLSX::TestTraversal, "136B Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "136B Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz 256
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests256P={
  {&PLSX::TestTraversal, "256B Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "256B Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz 257
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests257P={
  {&PLSX::TestTraversal, "257B Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "257B Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz 272
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests272P={
  {&PLSX::TestTraversal, "272B Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "272B Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz 288
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests288P={
  {&PLSX::TestTraversal, "288B Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "288B Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz 320
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests320P={
  {&PLSX::TestTraversal, "320B Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "320B Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz 384
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests384P={
  {&PLSX::TestTraversal, "384B Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "384B Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz 1984
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests1984P={
  {&PLSX::TestTraversal, "2kB Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "2kB Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz 8128
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests8128P={
  {&PLSX::TestTraversal, "8kB Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "8kB Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz 16192
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests16192P={
  {&PLSX::TestTraversal, "16kB Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "16kB Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz 32576
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests32576P={
  {&PLSX::TestTraversal, "32kB Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "32kB Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz 65152
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests65152P={
  {&PLSX::TestTraversal, "64kB Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "64kB Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

//L1 结构测试
//.............................................................................
//L1 容量
#define sz 8_B
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests8Ca={
    {&PLSX::TestTraversal, "L1 Data Capacity",
      kFullRandom, -8*1024, 24*1024}
};
#undef sz
#undef PLSX

//L1 地址容量
#define sz (3*32_B)
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests32Li={
    {&PLSX::TestTraversal, "L1 Address Capacity",
      kFullRandom, -1024, 3*1024}
};
#undef sz
#undef PLSX

#define sz (3*64_B)
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests64Li={
    {&PLSX::TestTraversal, "L1 Address Capacity",
      kFullRandom, -1024, 3*1024}
};
#undef sz
#undef PLSX

#define sz (3*128_B)
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests128Li={
    {&PLSX::TestTraversal, "L1 Address Capacity",
      kFullRandom, -512, 3*512}
};
#undef sz
#undef PLSX

#define sz (3*256_B)
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests256Li={
    {&PLSX::TestTraversal, "L1 Address Capacity",
      kFullRandom, -256, 3*256}
};
#undef sz
#undef PLSX

//.............................................................................
//L1 组相联度
/*
#define sz 128_kiB
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests128KA={
	{&PLSX::TestTraversal, "Test Associativity Length",
	  kFullRandom, -4, 12}
};
#undef sz
#undef PLSX
	
#define sz 64_kiB
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests64KA={
	{&PLSX::TestTraversal, "Test Associativity Length",
	  kFullRandom, -4, 12}
};
#undef sz
#undef PLSX
*/
#define sz 32_kiB
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests32KA={
	{&PLSX::TestTraversal, "L1 Associativity",
	  kFullRandom, -4, 12}
};
#undef sz
#undef PLSX

#define sz 16_kiB
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests16KA={
	{&PLSX::TestTraversal, "L1 Associativity",
	  kFullRandom, -4, 12}
};
#undef sz
#undef PLSX

#define sz 8_kiB
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests8KA={
	{&PLSX::TestTraversal, "L1 Associativity",
	  kFullRandom, 4, 20}
};
#undef sz
#undef PLSX

/*
#define sz 512
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests512C={
	{&PLSX::TestTraversal, "Test CacheLine Length - box128K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 128_kiB},
	{&PLSX::TestTraversal, "Test CacheLine Length - box64K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 64_kiB},
	{&PLSX::TestTraversal, "Test CacheLine Length - box32K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 32_kiB},
	{&PLSX::TestTraversal, "Test CacheLine Length - box16K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 16_kiB},
};
#undef sz
#undef PLSX
*/

//.............................................................................
//L1 分段（Sectoring）

#define sectoringTests(traversalPattern, name)								\
	{&PLSX::TestTraversal, name " box512K",									\
	  traversalPattern,	kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_kiB},\
	{&PLSX::TestTraversal, name " box256K",									\
	  traversalPattern,	kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 256_kiB},\
	{&PLSX::TestTraversal, name " box128K",									\
	  traversalPattern,	kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 128_kiB},\
	{&PLSX::TestTraversal, name " box64K",									\
	  traversalPattern,	kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 64_kiB},\
	{&PLSX::TestTraversal, name " box32K",									\
	  traversalPattern,	kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 32_kiB},\
	{&PLSX::TestTraversal, name " box16K",									\
	  traversalPattern,	kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 16_kiB},\
	{&PLSX::TestTraversal, name " box8K",									\
	  traversalPattern,	kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 8_kiB},	\
	{&PLSX::TestTraversal, name " box4K",									\
	  traversalPattern,	kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 4_kiB}, \
	{&PLSX::TestTraversal, name " box2K",									\
	  traversalPattern, kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 2_kiB},	\
	{&PLSX::TestTraversal, name " box1K",									\
	  traversalPattern,	kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 1_kiB}, \
	{&PLSX::TestTraversal, name " box512B",									\
	  traversalPattern,	kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_B},

#define sectoringTestsX(traversalPattern, name, ssz)						\
	{&PLSX::TestTraversal, name " box"#ssz"B",								\
	  traversalPattern,	kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, ssz},

#define sectoringTests256(traversalPattern, name)							\
	sectoringTestsX(traversalPattern, name, 256)
#define sectoringTests128(traversalPattern, name)							\
	sectoringTestsX(traversalPattern, name, 128)
#define sectoringTests64(traversalPattern, name)							\
	sectoringTestsX(traversalPattern, name, 64)
#define sectoringTests32(traversalPattern, name)							\
	sectoringTestsX(traversalPattern, name, 32)
#define sectoringTests16(traversalPattern, name)							\
	sectoringTestsX(traversalPattern, name, 16)
#define sectoringTests8(traversalPattern, name)								\
	sectoringTestsX(traversalPattern, name, 8)

#define sectoringTests256$(traversalPattern, name)							\
	sectoringTests(traversalPattern, name)									\
	sectoringTests256(traversalPattern, name)
#define sectoringTests128$(traversalPattern, name)							\
	sectoringTests256$(traversalPattern, name)									\
	sectoringTests128(traversalPattern, name)
#define sectoringTests64$(traversalPattern, name)							\
	sectoringTests128$(traversalPattern, name)									\
	sectoringTests64(traversalPattern, name)
#define sectoringTests32$(traversalPattern, name)							\
	sectoringTests64$(traversalPattern, name)								\
	sectoringTests32(traversalPattern, name)
#define sectoringTests16$(traversalPattern, name)							\
	sectoringTests32$(traversalPattern, name)								\
	sectoringTests16(traversalPattern, name)
#define sectoringTests8$(traversalPattern, name)							\
	sectoringTests16$(traversalPattern, name)								\
	sectoringTests8(traversalPattern, name)


#define sz 8
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests8C={
	sectoringTests8$(kFullRandom, "full random")
	sectoringTests8$(kSameRandomInBox_IncreasingBox, "same random, increasing box")
	sectoringTests8$(kDiftRandomInBox_IncreasingBox, "dift random, increasing box")
	sectoringTests8$(kRandomInBox_RandomBox, "dift random, random box")
	sectoringTests8$(kIncreasingInBox_RandomBox, "increasing, random box")
};
#undef sz
#undef PLSX

#define sz 16
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests16C={
	sectoringTests16$(kSameRandomInBox_IncreasingBox, "same random, increasing box")
	sectoringTests16$(kDiftRandomInBox_IncreasingBox, "dift random, increasing box")
	sectoringTests16$(kRandomInBox_RandomBox, "dift random, random box")
	sectoringTests16$(kIncreasingInBox_RandomBox, "increasing, random box")
};
#undef sz
#undef PLSX

#define sz 32
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests32C={
	sectoringTests32$(kSameRandomInBox_IncreasingBox, "same random, increasing box")
	sectoringTests32$(kDiftRandomInBox_IncreasingBox, "dift random, increasing box")
	sectoringTests32$(kRandomInBox_RandomBox, "dift random, random box")
	sectoringTests32$(kIncreasingInBox_RandomBox, "increasing, random box")
};
#undef sz
#undef PLSX

#define sz 64
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests64C={
	sectoringTests64$(kSameRandomInBox_IncreasingBox, "same random, increasing box")
	sectoringTests64$(kDiftRandomInBox_IncreasingBox, "dift random, increasing box")
	sectoringTests64$(kRandomInBox_RandomBox, "dift random, random box")
	sectoringTests64$(kIncreasingInBox_RandomBox, "increasing, random box")
};
#undef sz
#undef PLSX

#define sz 128
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests128C={
	sectoringTests128$(kSameRandomInBox_IncreasingBox, "same random, increasing box")
	sectoringTests128$(kDiftRandomInBox_IncreasingBox, "dift random, increasing box")
	sectoringTests128$(kRandomInBox_RandomBox, "dift random, random box")
	sectoringTests128$(kIncreasingInBox_RandomBox, "increasing, random box")
};
#undef sz
#undef PLSX

#define sz 256
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests256C={
	sectoringTests256$(kSameRandomInBox_IncreasingBox, "same random, increasing box")
	sectoringTests256$(kDiftRandomInBox_IncreasingBox, "dift random, increasing box")
	sectoringTests256$(kRandomInBox_RandomBox, "dift random, random box")
	sectoringTests256$(kIncreasingInBox_RandomBox, "increasing, random box")
};
#undef sz
#undef PLSX

//.............................................................................
//TLB 测试：kLatencyTLB_Probe

#define sz sizeofPage16K
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests16K={
	{&PLSX::TestTraversal, "TLB Linear Increasing 16K",
	  kLinearIncreasing, 8, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Linear Decreasing 16K",
	  kLinearDecreasing, 12, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Full Random 16K",
	  kFullRandom, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz sizeofPage16K64
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests16K64={
	{&PLSX::TestTraversal, "TLB Linear Increasing 16K64",
	  kLinearIncreasing, 16, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Linear Decreasing 16K64",
	  kLinearDecreasing, 16, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Full Random 16K64",
	  kFullRandom, 16, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Linear w/ random offset 16K64",
	  kRandomTLBOffset, 16, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Linear w/ random offset[line aligned] 16K64",
	  kRandomTLBOffsetLineAligned, 16, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Linear w/ random offset[permuted] 16K64",
	  kRandomTLBOffsetPermuted, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz sizeofPage8K64
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests8K64={
	{&PLSX::TestTraversal, "TLB Linear Increasing 8K64",
	  kLinearIncreasing, 16, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Linear Decreasing 8K64",
	  kLinearDecreasing, 16, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Full Random 8K64",
	  kFullRandom, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz sizeofPage32K64
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests32K64={
	{&PLSX::TestTraversal, "TLB Linear Increasing 32K64",
	  kLinearIncreasing, 16, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Linear Decreasing 32K64",
	  kLinearDecreasing, 16, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Full Random 32K64",
	  kFullRandom, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz sizeofPage64K64
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests64K64={
	{&PLSX::TestTraversal, "TLB Linear Increasing 64K64",
	  kLinearIncreasing, 16, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Linear Decreasing 64K64",
	  kLinearDecreasing, 16, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Full Random 64K64",
	  kFullRandom, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz sizeofPage128K64
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests128K64={
	{&PLSX::TestTraversal, "TLB Linear Increasing 128K64",
	  kLinearIncreasing, 16, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Linear Decreasing 128K64",
	  kLinearDecreasing, 16, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Full Random 128K64",
	  kFullRandom, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz sizeofPage256K64
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests256K64={
	{&PLSX::TestTraversal, "TLB Linear Increasing 256K64",
	  kLinearIncreasing, 8, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Linear Decreasing 256K64",
	  kLinearDecreasing, 8, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Full Random 256K64",
	  kFullRandom, 8, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz sizeofPage512K64
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests512K64={
	{&PLSX::TestTraversal, "TLB Linear Increasing 512K64",
	  kLinearIncreasing, 2, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Linear Decreasing 512K64",
	  kLinearDecreasing, 2, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Full Random 512K64",
	  kFullRandom, 2, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

/* 在我搞清楚系统的整体结构后，下面这些尺寸被认定为无关并弃用。
#define sz sizeofPage4K64
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests4K64={
	{&PLSX::TestTraversal, "TLB Linear Increasing",
	  kLinearIncreasing, 16, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Linear Decreasing",
	  kLinearDecreasing, 16, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Full Random",
	  kFullRandom, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz sizeofPage12K64
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests12K64={
	{&PLSX::TestTraversal, "TLB Linear Increasing",
	  kLinearIncreasing, 16, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Linear Decreasing",
	  kLinearDecreasing, 16, kMaxDepthBytes/sz},
	{&PLSX::TestTraversal, "TLB Full Random",
	  kFullRandom, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX
*/

//.............................................................................

#if 00
#define sz 96
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests96C={
	{&PLSX::TestTraversal, "random box512K",
	  kRandomInBox_RandomBox,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_kiB},
	{&PLSX::TestTraversal, "random box128K",
	  kRandomInBox_RandomBox,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 128_kiB},
	{&PLSX::TestTraversal, "random box64K",
	  kRandomInBox_RandomBox,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 64_kiB},
	{&PLSX::TestTraversal, "random box32K",
	  kRandomInBox_RandomBox,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 32_kiB},
	{&PLSX::TestTraversal, "random box16K",
	  kRandomInBox_RandomBox,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 16_kiB},
	{&PLSX::TestTraversal, "random box15K",
	  kRandomInBox_RandomBox,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 15_kiB},
	{&PLSX::TestTraversal, "random box9K",
	  kRandomInBox_RandomBox,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 9_kiB},
	{&PLSX::TestTraversal, "random box8K",
	  kRandomInBox_RandomBox,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 8_kiB},
	{&PLSX::TestTraversal, "random box2K",
	  kRandomInBox_RandomBox,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 2_kiB},
	{&PLSX::TestTraversal, "random box1K",
	  kRandomInBox_RandomBox,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 1_kiB},
	{&PLSX::TestTraversal, "random box.5K",
	  kRandomInBox_RandomBox,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_B},

/*
	{&PLSX::TestTraversal, "dual box128K",
	  kRandomInBox_RandomBox_Dual,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 128_kiB},
	{&PLSX::TestTraversal, "dual box64K",
	  kRandomInBox_RandomBox_Dual,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 64_kiB},
	{&PLSX::TestTraversal, "dual box32K",
	  kRandomInBox_RandomBox_Dual,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 32_kiB},
	{&PLSX::TestTraversal, "dual box16K",
	  kRandomInBox_RandomBox_Dual,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 16_kiB},
	{&PLSX::TestTraversal, "dual box8K",
	  kRandomInBox_RandomBox_Dual,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 8_kiB},
	{&PLSX::TestTraversal, "dual box2K",
	  kRandomInBox_RandomBox_Dual,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 2_kiB},
	{&PLSX::TestTraversal, "dual box1K",
	  kRandomInBox_RandomBox_Dual,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 1_kiB},
	{&PLSX::TestTraversal, "dual box.5K",
	  kRandomInBox_RandomBox_Dual,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_B},
*/
};
#undef sz
#undef PLSX

#define sz (3*96)
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests288C={
	{&PLSX::TestTraversal, "random box 3*128K",
	  kRandomInBox_RandomBox,
	    -3*kL1DepthTestBytes/sz, 3*kL1DepthTestBytes/sz, 3*128_kiB},
	{&PLSX::TestTraversal, "random box 3*64K",
	  kRandomInBox_RandomBox,
	    -3*kL1DepthTestBytes/sz, 3*kL1DepthTestBytes/sz, 3*64_kiB},
	{&PLSX::TestTraversal, "random box 3*32K",
	  kRandomInBox_RandomBox,
	    -3*kL1DepthTestBytes/sz, 3*kL1DepthTestBytes/sz, 3*32_kiB},
	{&PLSX::TestTraversal, "random box 3*16K",
	  kRandomInBox_RandomBox,
	    -3*kL1DepthTestBytes/sz, 3*kL1DepthTestBytes/sz, 3*16_kiB},
//	{&PLSX::TestTraversal, "random box 3*15K",
//	  kRandomInBox_RandomBox,
//	    -3*kL1DepthTestBytes/sz, 3*kL1DepthTestBytes/sz, 3*15_kiB},
//	{&PLSX::TestTraversal, "random box 3*9K",
//	  kRandomInBox_RandomBox,
//	    -3*kL1DepthTestBytes/sz, 3*kL1DepthTestBytes/sz, 3*9_kiB},
	{&PLSX::TestTraversal, "random box 3*8K",
	  kRandomInBox_RandomBox,
	    -3*kL1DepthTestBytes/sz, 3*kL1DepthTestBytes/sz, 3*8_kiB},
	{&PLSX::TestTraversal, "random box 3*2K",
	  kRandomInBox_RandomBox,
	    -3*kL1DepthTestBytes/sz, 3*kL1DepthTestBytes/sz, 3*2_kiB},
	{&PLSX::TestTraversal, "random box 3*1K",
	  kRandomInBox_RandomBox,
	    -3*kL1DepthTestBytes/sz, 3*kL1DepthTestBytes/sz, 3*1_kiB},
	{&PLSX::TestTraversal, "random box 3*.5K",
	  kRandomInBox_RandomBox,
	    -3*kL1DepthTestBytes/sz, 3*kL1DepthTestBytes/sz, 3*512_B},

/*
	{&PLSX::TestTraversal, "dual box 3*128K",
	  kRandomInBox_RandomBox_Dual,
	    -3*kL1DepthTestBytes/sz, 3*kL1DepthTestBytes/sz, 128_kiB},
	{&PLSX::TestTraversal, "dual box 3*64K",
	  kRandomInBox_RandomBox_Dual,
	    -3*kL1DepthTestBytes/sz, 3*kL1DepthTestBytes/sz, 3*64_kiB},
	{&PLSX::TestTraversal, "dual box 3*32K",
	  kRandomInBox_RandomBox_Dual,
	    -3*kL1DepthTestBytes/sz, 3*kL1DepthTestBytes/sz, 3*32_kiB},
	{&PLSX::TestTraversal, "dual box 3*16K",
	  kRandomInBox_RandomBox_Dual,
	    -3*kL1DepthTestBytes/sz, 3*kL1DepthTestBytes/sz, 3*16_kiB},
	{&PLSX::TestTraversal, "dual box 3*8K",
	  kRandomInBox_RandomBox_Dual,
	    -3*kL1DepthTestBytes/sz, 3*kL1DepthTestBytes/sz, 3*8_kiB},
	{&PLSX::TestTraversal, "dual box 3*2K",
	  kRandomInBox_RandomBox_Dual,
	    -3*kL1DepthTestBytes/sz, 3*kL1DepthTestBytes/sz, 3*2_kiB},
	{&PLSX::TestTraversal, "dual box 3*1K",
	  kRandomInBox_RandomBox_Dual,
	    -3*kL1DepthTestBytes/sz, 3*kL1DepthTestBytes/sz, 3*1_kiB},
	{&PLSX::TestTraversal, "dual box 3*.5K",
	  kRandomInBox_RandomBox_Dual,
	    -3*kL1DepthTestBytes/sz, 3*kL1DepthTestBytes/sz, 3*512_B},
*/
};
#undef sz
#undef PLSX
#endif //00

#if 0
#define sz 32
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests32C={
	{&PLSX::TestTraversal, "random box512K",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_kiB},
	{&PLSX::TestTraversal, "random box256K",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 256_kiB},
	{&PLSX::TestTraversal, "random box128K",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 128_kiB},
	{&PLSX::TestTraversal, "random box32K",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 32_kiB},
	{&PLSX::TestTraversal, "random box16K",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 16_kiB},
	{&PLSX::TestTraversal, "random box8K",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 8_kiB},
	{&PLSX::TestTraversal, "random box4K",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 4_kiB},
	{&PLSX::TestTraversal, "random box2K",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 1_kiB},
	{&PLSX::TestTraversal, "random box512B",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_B},
	{&PLSX::TestTraversal, "random box256B",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 256_B},
	{&PLSX::TestTraversal, "random box128B",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 128_B},
	{&PLSX::TestTraversal, "random box64B",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 64_B},
	{&PLSX::TestTraversal, "random box32B",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 32_B},
#if 0
	{&PLSX::TestTraversal, "dual box512K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_kiB},
	{&PLSX::TestTraversal, "dual box256K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 256_kiB},
	{&PLSX::TestTraversal, "dual box128K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 128_kiB},
	{&PLSX::TestTraversal, "dual box64K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 64_kiB},
	{&PLSX::TestTraversal, "dual box32K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 32_kiB},
	{&PLSX::TestTraversal, "dual box16K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 16_kiB},
	{&PLSX::TestTraversal, "dual box8K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 8_kiB},
	{&PLSX::TestTraversal, "dual box2K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 2_kiB},
	{&PLSX::TestTraversal, "dual box1K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 1_kiB},
	{&PLSX::TestTraversal, "dual box.5K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_B},

	{&PLSX::TestTraversal, "even box512K",
	  kRandomInBox_RandomBox_Even,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_kiB},
	{&PLSX::TestTraversal, "even box256K",
	  kRandomInBox_RandomBox_Even,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 256_kiB},
	{&PLSX::TestTraversal, "even box128K",
	  kRandomInBox_RandomBox_Even,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 128_kiB},
	{&PLSX::TestTraversal, "even box64K",
	  kRandomInBox_RandomBox_Even,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 64_kiB},
	{&PLSX::TestTraversal, "even box32K",
	  kRandomInBox_RandomBox_Even,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 32_kiB},
	{&PLSX::TestTraversal, "even box16K",
	  kRandomInBox_RandomBox_Even,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 16_kiB},
	{&PLSX::TestTraversal, "even box8K",
	  kRandomInBox_RandomBox_Even,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 8_kiB},
	{&PLSX::TestTraversal, "even box2K",
	  kRandomInBox_RandomBox_Even,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 2_kiB},
	{&PLSX::TestTraversal, "even box1K",
	  kRandomInBox_RandomBox_Even,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 1_kiB},
	{&PLSX::TestTraversal, "even box.5K",
	  kRandomInBox_RandomBox_Even,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_B},
/*
	{&PLSX::TestTraversal, "random box128K",
	  kRandomInBox_RandomBox,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 128_kiB},
	{&PLSX::TestTraversal, "random box64K",
	  kRandomInBox_RandomBox,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 64_kiB},
	{&PLSX::TestTraversal, "random box32K",
	  kRandomInBox_RandomBox,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 32_kiB},
	{&PLSX::TestTraversal, "random box16K",
	  kRandomInBox_RandomBox,
	    -kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 2_kiB},
*/
#endif//0
};
#undef sz
#undef PLSX
#endif //000

#if 000
#define sz 16
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests16C={
/*	{&PLSX::TestTraversal, "dual box512K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_kiB},
	{&PLSX::TestTraversal, "dual box256K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 256_kiB},
	{&PLSX::TestTraversal, "dual box128K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 128_kiB},
	{&PLSX::TestTraversal, "dual box64K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 64_kiB},
	{&PLSX::TestTraversal, "dual box32K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 32_kiB},
	{&PLSX::TestTraversal, "dual box16K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 16_kiB},
	{&PLSX::TestTraversal, "dual box2K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 2_kiB},
	{&PLSX::TestTraversal, "dual box1K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 1_kiB},
	{&PLSX::TestTraversal, "dual box.5K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_B},

	{&PLSX::TestTraversal, "even box512K",
	  kRandomInBox_RandomBox_Even,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_kiB},
	{&PLSX::TestTraversal, "even box256K",
	  kRandomInBox_RandomBox_Even,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 256_kiB},
	{&PLSX::TestTraversal, "even box128K",
	  kRandomInBox_RandomBox_Even,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 128_kiB},
	{&PLSX::TestTraversal, "even box64K",
	  kRandomInBox_RandomBox_Even,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 64_kiB},
	{&PLSX::TestTraversal, "even box32K",
	  kRandomInBox_RandomBox_Even,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 32_kiB},
	{&PLSX::TestTraversal, "even box16K",
	  kRandomInBox_RandomBox_Even,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 16_kiB},
	{&PLSX::TestTraversal, "even box2K",
	  kRandomInBox_RandomBox_Even,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 2_kiB},
	{&PLSX::TestTraversal, "even box1K",
	  kRandomInBox_RandomBox_Even,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 1_kiB},
	{&PLSX::TestTraversal, "even box.5K",
	  kRandomInBox_RandomBox_Even,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_B},
*/
	{&PLSX::TestTraversal, "random box512K",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_kiB},
	{&PLSX::TestTraversal, "random box256K",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 256_kiB},
	{&PLSX::TestTraversal, "random box128K",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 128_kiB},
	{&PLSX::TestTraversal, "random box32K",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 32_kiB},
	{&PLSX::TestTraversal, "random box16K",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 16_kiB},
	{&PLSX::TestTraversal, "random box8K",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 8_kiB},
	{&PLSX::TestTraversal, "random box4K",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 4_kiB},
	{&PLSX::TestTraversal, "random box2K",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 1_kiB},
	{&PLSX::TestTraversal, "random box512B",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_B},
	{&PLSX::TestTraversal, "random box256B",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 256_B},
	{&PLSX::TestTraversal, "random box128B",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 128_B},
	{&PLSX::TestTraversal, "random box64B",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 64_B},
	{&PLSX::TestTraversal, "random box32B",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 32_B},
	{&PLSX::TestTraversal, "random box16B",
	  kRandomInBox_RandomBox,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 16_B},

};
#undef sz
#undef PLSX
#endif //000

#if 0000
#define sz 128
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests128C={
	sectoringTests(kSameRandomInBox_IncreasingBox, "same random, increasing box")
	sectoringTests(kDiftRandomInBox_IncreasingBox, "dift random, increasing box")
	sectoringTests(kRandomInBox_RandomBox, "dift random, random box")
	sectoringTests(kIncreasingInBox_RandomBox, "increasing, random box")
/*
	{&PLSX::TestTraversal, "dual box128K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 128_kiB},
	{&PLSX::TestTraversal, "dual box64K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 64_kiB},
	{&PLSX::TestTraversal, "dual box32K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 32_kiB},
	{&PLSX::TestTraversal, "dual box16K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 16_kiB},

	{&PLSX::TestTraversal, "dual box2K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 2_kiB},
	{&PLSX::TestTraversal, "dual box1K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 1_kiB},
	{&PLSX::TestTraversal, "dual box.5K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_B},
*/
};
#undef sz
#undef PLSX

#define sz 256
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests256C={
	sectoringTests(kSameRandomInBox_IncreasingBox, "same random, increasing box")
	sectoringTests(kDiftRandomInBox_IncreasingBox, "dift random, increasing box")
	sectoringTests(kRandomInBox_RandomBox, "dift random, random box")
	sectoringTests(kIncreasingInBox_RandomBox, "increasing, random box")
/*
	{&PLSX::TestTraversal, "dual box128K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 128_kiB},
	{&PLSX::TestTraversal, "dual box64K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 64_kiB},
	{&PLSX::TestTraversal, "dual box32K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 32_kiB},
	{&PLSX::TestTraversal, "dual box16K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 16_kiB},

	{&PLSX::TestTraversal, "dual box2K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 2_kiB},
	{&PLSX::TestTraversal, "dual box1K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 1_kiB},
	{&PLSX::TestTraversal, "dual box.5K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_B},
*/
};
#undef sz
#undef PLSX

#endif //0000

#define sz 512
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests512C={
	sectoringTests(kSameRandomInBox_IncreasingBox, "same random, increasing box")
	sectoringTests(kDiftRandomInBox_IncreasingBox, "dift random, increasing box")
	sectoringTests(kRandomInBox_RandomBox, "dift random, random box")
	sectoringTests(kIncreasingInBox_RandomBox, "increasing, random box")
/*
	{&PLSX::TestTraversal, "dual box128K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 128_kiB},
	{&PLSX::TestTraversal, "dual box64K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 64_kiB},
	{&PLSX::TestTraversal, "dual box32K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 32_kiB},
	{&PLSX::TestTraversal, "dual box16K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 16_kiB},

	{&PLSX::TestTraversal, "dual box2K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 2_kiB},
	{&PLSX::TestTraversal, "dual box1K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 1_kiB},
	{&PLSX::TestTraversal, "dual box.5K",
	  kRandomInBox_RandomBox_Dual,
	    kL1DepthTestBytes/sz, kL1DepthTestBytes/sz, 512_B},
*/
};
#undef sz
#undef PLSX


//.............................................................................
/*
#define sz sizeofCacheLine64
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests64={
  {&PLSX::TestTraversal, "DiftRandomInBox RandomBox",
    kRandomInBox_RandomBox, sizeofPage16K/sz, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "FullRandom",
    kFullRandom, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

#define sz sizeofCacheLine256
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests256={
  {&PLSX::TestTraversal, "DiftRandomInBox RandomBox",
    kRandomInBox_RandomBox, sizeofPage16K/sz, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "FullRandom",
    kFullRandom, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX
*/
//.............................................................................
//主要延迟测试

#if 00000
#define sz sizeofCacheLine64
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests128={
  {&PLSX::TestTraversal, "Linear Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "Linear Decreasing",
    kLinearDecreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "SameRandomInBox IncreasingBox",
    kSameRandomInBox_IncreasingBox, sizeofPage16K/sz, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "DiftRandomInBox IncreasingBox",
    kDiftRandomInBox_IncreasingBox, sizeofPage16K/sz, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "DiftRandomInBox RandomBox",
    kRandomInBox_RandomBox, sizeofPage16K/sz, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "FullRandom",
    kFullRandom, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX
#endif //00000

#define sz sizeofCacheLine64
#define PLSX PerformLatencyStruct< Node<sz> >
static const vector< TestData<sz> > tests64={
  {&PLSX::TestTraversal, "Linear Increasing",
    kLinearIncreasing, 16, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "Linear Decreasing",
    kLinearDecreasing, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "SameRandomInBox IncreasingBox",
    kSameRandomInBox_IncreasingBox, sizeofPage16K/sz, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "DiftRandomInBox IncreasingBox",
    kDiftRandomInBox_IncreasingBox, sizeofPage16K/sz, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "DiftRandomInBox RandomBox",
    kRandomInBox_RandomBox, sizeofPage16K/sz, kMaxDepthBytes/sz},
  {&PLSX::TestTraversal, "FullRandom",
    kFullRandom, 16, kMaxDepthBytes/sz},
};
#undef sz
#undef PLSX

//=============================================================================

struct LatencyLengthCyclesVector:vector<
  tuple<size_t, size_t, double, double> >{
	LatencyLengthCyclesVector(
	  NumNodesVector& nv, DepthVector& dv, CyclesVector& cv){
		this->reserve( nv.size() );
		for(auto i=0; i<nv.size(); i++){
			this->push_back( tuple(
			  nv[i].first, dv[i], cv[i].first, cv[i].second) );
		}
	}
};

inline std::ostream& operator<<(std::ostream& os, LatencyLengthCyclesVector const& lcv){
	for(auto i=0; i<lcv.size(); i++){
		auto numNodes=get<0>(lcv[i]);
		auto depth   =get<1>(lcv[i]);
		auto cycles  =get<2>(lcv[i]);
		auto ns      =get<3>(lcv[i]);
		os<<fixed<<setprecision(0)
		  <<setw(12)
			<<numNodes
		  <<setw(12)
			<<depth
		  <<setw(12)
		  	<<cycles
		  <<setw(8)<<setprecision(1)
		  	<<cycles/numNodes
		  <<setw(8)<<setprecision(1)
		  	<<ns/numNodes
		  <<setw(8)<<setprecision(1)<<cycles/ns
		  <<std::endl;;
		}
	return os<<std::endl;
}
//=============================================================================

static inline pair<double, double> scalePair(pair<double, double> in, int scale){
	return pair(in.first/scale, in.second/scale);
}

template <uint nodeSizeInB>
  static void PerformLatencyProbeReally(
    const vector< TestData<nodeSizeInB> > testsV){

	for(auto& testData:testsV){
		NumNodesVector nV(
		  testData.lowerNumNodes, testData.upperNumNodes, nodeSizeInB);
		DepthVector  dV;
		CyclesVector cyclesV;
//遍历不同的内存区域大小
	for(auto& nodes_ic:nV){
		auto numNodes=nodes_ic.first;
		auto ic      =nodes_ic.second;
		auto pls=new PLS(numNodes,
		  testData.traversalPattern, testData.boxSizeInB);
//cout << pls->numNodes;
//遍历外层循环次数（取平均）以及
//    内层循环次数（均摊性能监控开销）
		CycleAverager cycleAverager(1, kFastMode?1:3);
		cyclesV.push_back(scalePair( cycleAverager([=](){
				std::invoke( testData.fn, pls, pls->numNodes*ic );
		}), ic));
		nodes_ic=pair(pls->numNodes, ic);
		dV.push_back(pls->depth);
		delete pls;
	};
	cout<<testData.name<<endl;
	LatencyLengthCyclesVector lcv(nV, dV, cyclesV);
	cout<<lcv;
	};
};

//\\\-- 添加 div 延迟，看看预取器是否能跑得更快
//\\\-- 添加随机偏移以引发 TLB 抖动（thrash）

/*
对于步长预取（stride prefetch），尝试节点大小 63, 64
127, 128
16K+128
32K+128, ...
（以及反向遍历？）

对于区域预取（region prefetch），尝试更小和更大的区域
1M, 256K, 64k 是否仅预取到 L2？
*/

void PerformLatencyProbe(ProbeType probeType){

	auto const
	  hLine="---------------------------------------------------------------";

	cout<<"Latency Tests"<<endl;
	cout<<fixed
	    <<setw(12)<<"numNodes"<<setw(12)<<"depth"
	    <<setw(12)<<"cycles"
	    <<setw(10)<<"cyc/node"<<setw(8)<<"ns/node"<<setw(8)<<"cyc/ns"
	    <<endl;

	if(probeType==kLatency8B_Probe || probeType==kLatencyAll_Probe){
		//缓存内指针追逐（pointer chasing）及线性预取
		cout<<hLine<<endl
		  <<"Using 8B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<sizeofPtr>(tests1);

		//带负载（payload）的指针追逐变体
		cout<<hLine<<endl
		  <<"Using 32B-sized node (to test payload reductions)"<<endl<<endl;
		PerformLatencyProbeReally<sizeofPtr4>(tests4);

/* 最初用于摸清情况的测试，写于确认缓存行长度之前
		cout<<hLine<<endl
		  <<"Using 512B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<512>(tests512C);
		cout<<hLine<<endl
		  <<"Using 256B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<256>(tests256C);
		cout<<hLine<<endl
		  <<"Using 128B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<128>(tests128C);
		cout<<hLine<<endl
		  <<"Using 64B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<64>(tests64C);
		cout<<hLine<<endl
		  <<"Using 32B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<32>(tests32C);
*/
	}

	if(probeType==kLatencyStride_Probe || probeType==kLatencyAll_Probe){
		//测试步长预取器
		cout<<hLine<<endl
		  <<"Using 63B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<63>(tests63P);

		cout<<hLine<<endl
		  <<"Using 64B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<64>(tests64P);

		cout<<hLine<<endl
		  <<"Using 65B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<65>(tests65P);

		cout<<hLine<<endl
		  <<"Using 120B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<120>(tests120P);

		cout<<hLine<<endl
		  <<"Using 121B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<121>(tests121P);

		cout<<hLine<<endl
		  <<"Using 127B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<127>(tests127P);

		cout<<hLine<<endl
		  <<"Using 128B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<128>(tests128P);

		cout<<hLine<<endl
		  <<"Using 136B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<136>(tests136P);

		cout<<hLine<<endl
		  <<"Using 256B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<256>(tests256P);

		cout<<hLine<<endl
		  <<"Using 257B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<257>(tests257P);

		cout<<hLine<<endl
		  <<"Using 272B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<272>(tests272P);

		cout<<hLine<<endl
		  <<"Using 288B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<288>(tests288P);

		cout<<hLine<<endl
		  <<"Using 320B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<320>(tests320P);

		cout<<hLine<<endl
		  <<"Using 384B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<384>(tests384P);

		cout<<hLine<<endl
		  <<"Using 31*64B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<1984>(tests1984P);

		cout<<hLine<<endl
		  <<"Using 8kB-64B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<8128>(tests8128P);

		cout<<hLine<<endl
		  <<"Using 16kB-3*64B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<16192>(tests16192P);

		cout<<hLine<<endl
		  <<"Using 32kB-3*64B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<32576>(tests32576P);

		cout<<hLine<<endl
		  <<"Using 64kB-3*64B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<65152>(tests65152P);
	}


	if(probeType==kLatencyTLB_Probe || probeType==kLatencyAll_Probe){
/* 同样是临时测试，直到我们验证了页面大小
		//测试 TLB 行为（假设 4KiB+64 页面）
		cout<<hLine<<endl
		  <<"Using 4kiB+64 sized node"<<endl<<endl;
		PerformLatencyProbeReally<sizeofPage4K64>(tests4K64);

		//测试 TLB 行为（假设 12KiB+64 页面）
		cout<<hLine<<endl
		  <<"Using 12kiB+64 sized node"<<endl<<endl;
		PerformLatencyProbeReally<sizeofPage12K64>(tests12K64);

		//测试 TLB 行为（假设 32KiB+64 页面）
		cout<<hLine<<endl
		  <<"Using 32kiB+64 sized node"<<endl<<endl;
		PerformLatencyProbeReally<sizeofPage32K64>(tests32K64);
*/

		//测试 TLB 行为
		cout<<hLine<<endl
		  <<"Using 16kiB sized node"<<endl<<endl;
		PerformLatencyProbeReally<sizeofPage16K>(tests16K);

		//测试 TLB 行为（使用 16kiB+64）
		cout<<hLine<<endl
		  <<"Using 16kiB+64 sized node"<<endl<<endl;
		PerformLatencyProbeReally<sizeofPage16K64>(tests16K64);

		//测试 TLB 行为（假设 8KiB+64 页面）
		cout<<hLine<<endl
		  <<"Using 8kiB+64 sized node"<<endl<<endl;
		PerformLatencyProbeReally<sizeofPage8K64>(tests8K64);

		cout<<hLine<<endl
		  <<"Using 32kiB+64 sized node"<<endl<<endl;
		PerformLatencyProbeReally<sizeofPage32K64>(tests32K64);

		cout<<hLine<<endl
		  <<"Using 64kiB+64 sized node"<<endl<<endl;
		PerformLatencyProbeReally<sizeofPage64K64>(tests64K64);

		cout<<hLine<<endl
		  <<"Using 128kiB+64 sized node"<<endl<<endl;
		PerformLatencyProbeReally<sizeofPage128K64>(tests128K64);

		cout<<hLine<<endl
		  <<"Using 256kiB+64 sized node"<<endl<<endl;
		PerformLatencyProbeReally<sizeofPage256K64>(tests256K64);

		cout<<hLine<<endl
		  <<"Using 512kiB+64 sized node"<<endl<<endl;
		PerformLatencyProbeReally<sizeofPage512K64>(tests512K64);
	}

	if(0 /*probeType==kL1CacheStructure_Probe || probeType==kLatencyAll_Probe*/){
/* 这些测试基本印证了我们通过其他手段得出的结论
- L1 容量为 128K，由 2048 个长度为 64B 的缓存行组成
- 在最粗浅的层面上，该缓存看起来像 8 路组相联，但正如我们所见，
其中存在许多复杂细节，要想测出这些细节
（具体如何对路进行哈希、混入了多少物理地址位），
代码需要写得精细得多。
		//L1 容量测试
		cout<<hLine<<endl<<"L1 Capacity Tests"<<endl
		  <<"Using 8B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<8_B>(tests8Ca);

		//L1 缓存行长度测试
		cout<<hLine<<endl<<"L1 Line Length Tests"<<endl
		  <<"Using (3*)32B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<3*32_B>(tests32Li);
		cout<<hLine<<endl
		  <<"Using (3*)64B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<3*64_B>(tests64Li);
		cout<<hLine<<endl
		  <<"Using (3*)128B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<3*128_B>(tests128Li);

		//L1 组相联度测试
		cout<<hLine<<endl<<"L1 Associativity Tests"<<endl
		  <<"Using 32kiB-sized node"<<endl<<endl;
		PerformLatencyProbeReally<32_kiB>(tests32KA);
		cout<<hLine<<endl
		  <<"Using 16kiB-sized node"<<endl<<endl;
		PerformLatencyProbeReally<16_kiB>(tests16KA);
		cout<<hLine<<endl
		  <<"Using 8kiB-sized node"<<endl<<endl;
		PerformLatencyProbeReally<8_kiB>(tests8KA);
*/

//L1 分段测试
	cout<<hLine<<endl<<"L1 Sectoring Tests"<<endl
	  <<"Using 32B-sized node"<<endl<<endl;
	PerformLatencyProbeReally<32>(tests32C);
	cout<<hLine<<endl
	  <<"Using 16B-sized node"<<endl<<endl;
	PerformLatencyProbeReally<16>(tests16C);
	cout<<hLine<<endl
	  <<"Using 8B-sized node"<<endl<<endl;
	PerformLatencyProbeReally<8>(tests8C);

	cout<<hLine<<endl
	  <<"Using 64B-sized node"<<endl<<endl;
	PerformLatencyProbeReally<64>(tests64C);
	cout<<hLine<<endl
	  <<"Using 128B-sized node"<<endl<<endl;
	PerformLatencyProbeReally<128>(tests128C);
	cout<<hLine<<endl
	  <<"Using 256B-sized node"<<endl<<endl;
	PerformLatencyProbeReally<256>(tests256C);
	}
	
	if(/*probeType==kL1CacheStructure_Probe || probeType==kLatencyAll_Probe*/ 1){
		cout<<hLine<<endl
		  <<"Using 64B-sized node"<<endl<<endl;
		PerformLatencyProbeReally<64>(tests64);
	}
};
//=============================================================================
