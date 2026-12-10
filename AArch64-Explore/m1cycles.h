#ifndef M1CYCLES_H
#define M1CYCLES_H

#include <cstdint>
#include <algorithm>
#include <iostream>
#include <iomanip>
#include <vector>
#include <array>
using namespace std;

#include <mach/mach_time.h>
#include <sys/sysctl.h>
#define COUNTERS_COUNT 			10
#define VARIABLE_COUNTERS_COUNT (COUNTERS_COUNT-2)

#define kUsePCore	true
//.............................................................................

#pragma mark 简介
/*
	用于操作计数器值的直观封装类。
	我们所需的基本操作包括：
	- 减法（计算被测基准代码执行前后的差值）
	- 加法（累加连续多次测量值以求平均值）
	- 最小值与最大值
	
	我们将计数器值保存在原始数组中，从而无论如何修改计数器配置，
	都能复用同一套代码。
	
	唯一需要随配置调整的部分是流输出运算符 <<，
	你可能需要频繁修改具体要输出的内容及其格式。
	
	相信我，将所有计数器和时间都作为 double 而非 uint64 处理，
	并在读取时一次性完成转换，*绝对*是最优的做法。其他任何方式都会痛苦得多！
*/
//=============================================================================

//从设计美感上看，这样写还不够理想！
//我们本应区分点值（单次读取的计数器或时间戳）
//与差值（两个点值之间的差）。
//-= 仅适用于点值；+= 和 / 仅适用于差值。
//有空我会把这里整理清楚。

struct counters_t:array<double, COUNTERS_COUNT>{
	counters_t(double* ptr){
		for(auto j=0; j<COUNTERS_COUNT; j++){
			(*this)[j]=ptr[j];
		}
	}
};

struct PerformanceCounters{
	double valuesA[COUNTERS_COUNT];
	double const* valuesF() const {return valuesA;};
	double const* valuesC() const {return valuesA+2;};

	double realtime_ns;

	PerformanceCounters(unsigned long long* other, double realtime_ns):
	  realtime_ns(realtime_ns){
		for(auto i=0; i<COUNTERS_COUNT; i++){
			valuesA[i]=other[i];
		}
	}

	PerformanceCounters(double other):
	  realtime_ns(other){
		for(auto i=0; i<COUNTERS_COUNT; i++){
			valuesA[i]=other;
		}
	}
	PerformanceCounters(){};

	//...........................................................................

	inline double cycles()  {return valuesF()[0];}
	inline double retireds(){return valuesF()[1];}

	inline double get_ns(){
	    return realtime_ns;
	}


	//...........................................................................
	//是的，这实际上是 "-=" 的相反操作（用 other 减去当前值）。
	//尽管吐槽吧，但这在实际使用中方便得多！
	inline PerformanceCounters& operator-=(const PerformanceCounters& other){
		for(auto i=0; i<COUNTERS_COUNT; i++){
			valuesA[i]=other.valuesA[i]-valuesA[i];
		}
		realtime_ns=other.realtime_ns-realtime_ns;
    	return *this;
  	}
	inline PerformanceCounters& operator+=(const PerformanceCounters& other){
		for(auto i=0; i<COUNTERS_COUNT; i++){
			valuesA[i]+=other.valuesA[i];
		}
		realtime_ns+=other.realtime_ns;
    	return *this;
  	}

	//最小值
	inline PerformanceCounters& operator&=(const PerformanceCounters& other){
		for(auto i=0; i<COUNTERS_COUNT; i++){
			valuesA[i]=std::min(valuesA[i], other.valuesA[i]);
		}
		realtime_ns=std::min(realtime_ns, other.realtime_ns);
    	return *this;
  	}
	//最大值
	inline PerformanceCounters& operator|=(const PerformanceCounters& other){
		for(auto i=0; i<COUNTERS_COUNT; i++){
			valuesA[i]=std::max(valuesA[i], other.valuesA[i]);
		}
		realtime_ns=std::max(realtime_ns, other.realtime_ns);
    	return *this;
  	}
  	inline PerformanceCounters& Min(const PerformanceCounters& other){
    	*this&=other;
    	return *this;
	}
  	inline PerformanceCounters& Max(const PerformanceCounters& other){
    	*this|=other;
    	return *this;
	}

	inline PerformanceCounters& operator/=(double numerator){
    	for(auto i=0; i<COUNTERS_COUNT; i++){
    		valuesA[i]/=numerator;
		}
		realtime_ns/=numerator;
    	return *this;
	}
	friend PerformanceCounters& operator/(
		PerformanceCounters& thiss, double numerator){
		return thiss/=numerator;
	}
};
//.............................................................................

//注意这里的 inline（与所有其他 inline 一样）主要不是为了优化，
//而是为了绕过 C++ 的单一定义规则（ODR），避免链接器报错。
//否则就必须把函数从头文件移到 C++ 源文件中。
inline std::ostream& operator<<(std::ostream& os, PerformanceCounters const& other){
/*
	return os<<fixed<<setprecision(8)<<setw(4)
		     <<"cycles "   <<other.valuesF[0]
			 <<" retires " <<other.valuesF[1]
			 <<" decodes " <<other.valuesC[5]
			 <<" branches "<<other.valuesC[3]
			 <<" br msprd "<<other.valuesC[4]
//			 <<" ratio "  <<other.values[1]/other.values[7]
			 <<std::endl;
*/
	return os<<fixed<<setprecision(0)<<setw(4)
		     <<"cycles "   <<other.valuesF()[0]
			 <<std::endl;
};
//=============================================================================

void setup_performance_counters(bool fUsePCore, int const* eventsArray);
extern PerformanceCounters get_counters(void);

//=============================================================================

//以上是基础功能，用 C 语言重写应该也能轻松实现。
//下面我们利用 C++ 特性，为各种常用操作提供便捷的语法封装。

static int kCaptureAllCounters=0;
struct CycleAverager{
	static uint const kInnerCount=1;
	static uint const kOuterCount=5;
	enum AveragingMethod{
		kMean, kMin, kMax
	};
	
	uint            innerCount, outerCount;
	AveragingMethod averagingMethod;

	CycleAverager(uint innerCount=kInnerCount, uint outerCount=kOuterCount,
	  AveragingMethod averagingMethod=kMin):
	    innerCount(innerCount), outerCount(outerCount),
	    averagingMethod(averagingMethod){};
	pair<double, double> operator()( std::function<void(void)> probe );
	pair<counters_t, double> operator()( std::function<void(void)> probe, int );
};


typedef	vector<size_t> LengthsVector;
typedef vector< pair<double,double> > CyclesVector;
typedef vector< pair<counters_t,double> > CyclesVectorB;

inline std::ostream& operator<<(std::ostream& os, CyclesVector const& cv){
	for(auto i=0; i<cv.size(); i++){
		os<<fixed<<setprecision(0)
		  <<setw(10)<<cv[i].first
		  <<setw(10)<<cv[i].second
		  <<std::endl;
		}
	return os;
}


/*
struct LengthCyclesVector:vector< pair<size_t, double> > {
	LengthCyclesVector(LengthsVector& lv, CyclesVector& cv){
		this->reserve( lv.size() );
		//没错，这里本该可以直接用 zip() 的。但就像 C++ 一贯的风格那样，
		//尽管大家早在 C++11 之前就想要这个特性了，直到 C++20 它依然缺席。
		for(auto i=0; i<lv.size(); i++){
			this->push_back(  pair(lv[i], cv[i])  );
		}
	}
};

inline std::ostream& operator<<(std::ostream& os, LengthCyclesVector const& lcv){
	for(auto i=0; i<lcv.size(); i++){
		os<<fixed<<setprecision(0)<<setw(8)
			<<lcv[i].first<<" "
		  <<setw(8)
		  	<<lcv[i].second<<" "
		  <<setw(8)<<setprecision(2)
		  	<<lcv[i].first/lcv[i].second
		  <<std::endl;;
		}
	return os<<std::endl;
}*/
//=============================================================================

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



#endif
