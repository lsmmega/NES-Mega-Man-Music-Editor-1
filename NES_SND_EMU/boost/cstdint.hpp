
// Boost substitute. For full boost library see http://boost.org
#include <stdint.h>
#ifndef BOOST_CSTDINT_HPP
#define BOOST_CSTDINT_HPP

#if BLARGG_USE_NAMESPACE
	#include <climits>
#else
	#include <limits.h>
#endif

BLARGG_BEGIN_NAMESPACE( boost )

#if BLARGG_USE_NAMESPACE

typedef ::uint8_t  uint8_t;
typedef ::int8_t   int8_t;
typedef ::uint16_t uint16_t;
typedef ::int16_t  int16_t;
typedef ::uint32_t uint32_t;
typedef ::int32_t  int32_t;

#endif

BLARGG_END_NAMESPACE

#endif

