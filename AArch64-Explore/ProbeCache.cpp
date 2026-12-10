//
//  ProbeCache.cpp
//  AArch64-Explore
//
//  由 Maynard Handley 创建于 10/28/21。
//

#include <algorithm>
#include <random>
#include <assert.h>
#include <iostream>

#include "General.h"
#include "Probes.h"
#include "m1cycles.h"
//=============================================================================

/*
这里的核心思想是：
- 猜测一个 cache line 长度，
- 观察其行为表现，然后
- 不断重复，直到找到行为表现一致的长度。
第二个关键要素是，必须确保关键路径（critical path）是绝对关键的，
不能将任何与时序相关的操作移出关键路径，否则它会被 OoO 乱序执行优化掉。
因此，整个基准测试基于链表指针追逐（pointer chasing），并假设
——这一点还需实测验证！——即便 CPU 再智能，也无法掩盖这些操作的本质开销。

假设实际的 cache line 长度为 128B，而我们猜测的长度为 128。
暂且假设缓存中没有任何数据，且存在预取（prefetching）。
那么，如果我们先加载第一行的 [0]，再尝试访问半行位置的元素 [128/2]。
第一次访问将耗费 L2 周期，第二次耗费 3 周期；如果我们对下一行、再下一行重复此过程，
总开销将为 N*(L2+3)。

现在假设我们猜测 cache line 长度为 256 并做同样的测试。
同样，第一次访问耗费 L2 周期，但第二次对 [256/2] 的访问也将耗费 L2 周期，
因为它引用了另一条不同的 cache line，因此此时的总开销将变为 N*(L2+L2)。

但当然，预取和缓存复用都是需要考虑的问题。
因此，我们需要设计得更加精巧一些：

(a) 我们不直接分配一个完整 cache line 大小的节点，而是分配两个各占半行大小的节点。
(b) 我们将这些节点链接成一条链。每个偶数节点指向与其配对的半行节点
（也就是说，先加载 [0]，它指向 [l/2]），而该半行节点再指向一个随机的偶数节点。
我们对足够多的行执行此操作以覆盖 1 MB 空间，这远大于 L1（但小于 L2！），
从而保证每次 [0] 的访问都是一次 L2 访问。
*/

static uint64_t kOne;

// 在反复沿链表循环遍历时，需要查找的节点数量。
static auto kNumTraversals=1_M;

	enum CacheStyle {
		kLinearIncreasing,
		kLinearDecreasing,
//		kSameRandomInBox_IncreasingBox,
//		kDiftRandomInBox_IncreasingBox,
//		kRandomInBox_RandomBox,
		kLinearIncreasingBlocked,
		kFullRandom01,
		kFullRandom0Half
	};





template<size_t l>
  struct PerformCacheStruct{

	static auto const kGuessLineSize256H=256_B/2;
	static auto const kGuessLineSize128H=128_B/2;
	static auto const kGuessLineSize64H =64_B/2;
/*
	enum CacheStyle {
		kLinearIncreasing,
		kLinearDecreasing,
//		kSameRandomInBox_IncreasingBox,
//		kDiftRandomInBox_IncreasingBox,
//		kRandomInBox_RandomBox,
		kFullRandom01,
		kFullRandom0Half
	};
*/

	//.........................................................................

	struct Node{
	  union{
			struct{
				Node*    next;
				uint64_t payload;
			};
			std::byte padding[l];
	};};

	static auto const kL2Bytes=1_MiB;
	static auto const kNumNodes=kL2Bytes/sizeof(Node);
	static auto const kNumLines=kNumNodes/2;
	// 请记住，每个节点的大小是半条 cache line！

	Node nodes[kNumNodes];

	static void TraverseList(Node* head, size_t numOps) {
		while(numOps--){head=head->next;
//			head+=padding[1];
/*			head+=( (uint64_t)head^(uint64_t)head ) ;

			head=(Node*)((uint64_t)head|( kOne<<60) );
			head=(Node*)((uint64_t)head&( ~(kOne-1)) );
			head=(Node*)((uint64_t)head|( kOne<<59) );
			head=(Node*)((uint64_t)head&( ~(kOne-1)>>1) );
			head=(Node*)((uint64_t)head|( kOne<<58) );
			head=(Node*)((uint64_t)head&( ~(kOne-1)>>2) );
*/
//			head=(Node*)((uint64_t)head/kOne);
		}
		NO_OPTIMIZE(head==NULL);
	};
/*	static void ReduceList(Node* head, size_t numOps) {
		uint64_t dummy=0;
		while(numOps--){dummy+=head->payload; head=head->next;}
		NO_OPTIMIZE(head==NULL);
		NO_OPTIMIZE(dummy==0);
	};
*/
	//.........................................................................
	PerformCacheStruct(CacheStyle cacheStyle){
		// 内存占用与访问模式完全体现在节点链接的构造过程中。

	// 用来强制生成一个编译器无法识别并优化掉的 1 的小把戏。
	// 很脆弱！
		kOne=( (long)this^(long)this +1);


		switch(cacheStyle){
		case kLinearIncreasing:
			for(auto i=0; i<kNumLines-1; i++){
				nodes[2*i+0 ].next=&nodes[2*i+2];
			}
			nodes[2*(kNumLines-1)].next=&nodes[2*0];
			return;

		case kLinearDecreasing:
			for(auto i=kNumLines-1; i>0; i--){
				nodes[2*i].next=&nodes[2*(i-1)];
			}
			nodes[2*0].next=&nodes[2*(kNumLines-1)];
			return;

	case kLinearIncreasingBlocked:{
			auto kBlockNumLines=128_kiB/(l*2);
			auto kNumBlocks=kNumLines/kBlockNumLines;
// ^^ 这里应该是 1MB/128kB 吗 ???
			auto nodes=this->nodes;

			for(auto k=0; k<kNumBlocks; k++){
				for(auto i=0; i<kBlockNumLines-1; i++){
					nodes[2*i+0 ].next=&nodes[2*i+2];
				}
				nodes[2*(kBlockNumLines-1)+0].next=&nodes[2*0+1];
				for(auto i=0; i<kBlockNumLines-1; i++){
					nodes[2*i+1 ].next=&nodes[2*i+3];
				}
				nodes[2*(kBlockNumLines-1)+1].next=&nodes[2*kBlockNumLines+0];
				
				nodes+=2*kBlockNumLines;
			};
				nodes[-1].next=&this->nodes[2*0+0];
			return;}


		case kFullRandom0Half:
			// 生成索引 1..kNumLines-1 的随机排列；
			std::mt19937 ran32;
			std::vector<uint64_t> indices(kNumLines-1);
			std::generate(
			  indices.begin(), indices.end(),[n=1]()mutable{return n++;});
			std::shuffle(indices.begin(), indices.end(), ran32);

			uint64_t ix=0, nix;
				
			ix=0;
			for(uint64_t j=0; j<kNumLines-1; j++){
				nix=indices[j];
				nodes[2*ix+0 ].next=&nodes[2*ix+1 ];
				nodes[2*ix+1 ].next=&nodes[2*nix+0];
				ix=nix;
			}

			// 链接回头部，即下一个块（box）的 [0]。
			nodes[2*ix+0 ].next=&nodes[2*ix+1 ];
			nodes[2*ix+1 ].next=&nodes[2*0 +0 ];
		};
	};
	//.........................................................................

	void TestTraversal(){
//		TraverseList(this->nodes, kNumTraversals);
		auto head=this->nodes;
		auto numOps=kNumTraversals;
		while(numOps--){head=head->next;
/*			head+=(int)head->padding[63];

			head=(Node*)((uint64_t)head|( kOne<<60) );
			head=(Node*)((uint64_t)head&( ~(kOne-1)) );
			head=(Node*)((uint64_t)head|( kOne<<59) );
			head=(Node*)((uint64_t)head&( ~(kOne-1)>>1) );
			head=(Node*)((uint64_t)head|( kOne<<58) );
			head=(Node*)((uint64_t)head&( ~(kOne-1)>>2) );
*/
//			head=(Node*)((uint64_t)head/kOne);
		}
		NO_OPTIMIZE(head==NULL);
	};

	static const int kNumTests=1;

/*
	testMemberFn tests[kNumTests]={
	  &PerformLatencyStruct::TestReduceNaive,
	  &PerformLatencyStruct::TestReduce,
	  &PerformLatencyStruct::TestCopy,
	  &PerformLatencyStruct::TestWrite,
	  &PerformLatencyStruct::TestAdd,
	  &PerformLatencyStruct::TestFMAC,
	  &PerformLatencyStruct::TestOverwrite};
*/
};

void PerformCacheProbe(){//BandwidthProbeData& bpd){
// 循环执行测试
// 需要将其拆分为多次调用 —— 无法对模板实例化进行循环

	{
		CyclesVector  cycles;
		CycleAverager cycleAverager;
		auto* pcs64=new PerformCacheStruct<32>(
//		  PerformCacheStruct<0>::kGuessLineSize64H>(
//65>
			kLinearIncreasingBlocked);
//		    kLinearIncreasing);
		cycles.push_back( cycleAverager([=](){
				pcs64->TestTraversal();
		}));
		cout<<setw(4)
			<<2*sizeof(pcs64->nodes[0])
		    <<"  "<<setprecision(4)
		    <<cycles[0].first/kNumTraversals<<endl;
	}
	
	{
		CyclesVector  cycles;
		CycleAverager cycleAverager;
		auto* pcs128=new PerformCacheStruct<
		  PerformCacheStruct<0>::kGuessLineSize128H>(
//		    kLinearIncreasing);
			kLinearIncreasingBlocked);
		cycles.push_back( cycleAverager([=](){
				pcs128->TestTraversal();
		}));
		cout<<setw(4)
			<<2*sizeof(pcs128->nodes[0])
		    <<"  "<<setprecision(4)
		    <<cycles[0].first/kNumTraversals<<endl;
	}

	{
		CyclesVector  cycles;
		CycleAverager cycleAverager;
		auto* pcs256=new PerformCacheStruct<
		  PerformCacheStruct<0>::kGuessLineSize256H>(
		    kLinearIncreasing);
		cycles.push_back( cycleAverager([=](){
				pcs256->TestTraversal();
		}));
		cout<<setw(4)
			<<2*sizeof(pcs256->nodes[0])
		    <<"  "<<setprecision(4)
		    <<cycles[0].first/kNumTraversals<<endl;
	}

	{
		CyclesVector  cycles;
		CycleAverager cycleAverager;
		auto* pcs256=new PerformCacheStruct<
		  256>(
		    kLinearIncreasing);
		cycles.push_back( cycleAverager([=](){
				pcs256->TestTraversal();
		}));
		cout<<setw(4)
			<<2*sizeof(pcs256->nodes[0])
		    <<"  "<<setprecision(4)
		    <<cycles[0].first/kNumTraversals<<endl;
	}

};
//=============================================================================


/*
64;32 	 12	->19   (带除法)	(21+4 -> 17+4+4?
128;64	 17 ->25.x					(17+17? +8
256;128	 17 ->25.x					(17+17? +8
额外开销为 5

对 head 执行按位或（or）后仍然是 12

 */
