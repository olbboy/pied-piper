/* alp-shim.cpp — ALP and ALP-RD of https://github.com/cwida/ALP behind two C
 * functions, for bench-sensor.py. The library encodes vectors of 1024 values but
 * defines no file format, so what a reader needs is laid out here without any
 * padding: per 100 vectors the scheme (and dictionary), per vector the widths,
 * the base, the packed values and the exceptions.
 *
 *   clang++ -O3 -march=native -std=c++17 -shared -fPIC -I<ALP>/include \
 *       -o alp-shim.so bench/alp-shim.cpp <ALP>/src/{falp,fastlanes_*}.cpp */
#include "alp.hpp"
#include <cstring>

namespace {
constexpr size_t V = alp::config::VECTOR_SIZE, RG = alp::config::ROWGROUP_SIZE;
struct alignas(64) bufs {
	double   val[V], exc[V], smp[V];
	int64_t  enc[V], packed[V], base[V];
	uint64_t right[V], pright[V];
	uint16_t left[V], pleft[V], rexc[V], pos[V], cnt[V];
};
template <typename T> void put(uint8_t*& p, const T* v, size_t n = 1) { memcpy(p, v, n * sizeof(T)); p += n * sizeof(T); }
template <typename T> void get(const uint8_t*& p, T* v, size_t n = 1) { memcpy(v, p, n * sizeof(T)); p += n * sizeof(T); }
} // namespace

extern "C" size_t alp_max(size_t n) { return (n / V + 1) * (V * 12 + 64) + (n / RG + 1) * 64; }

extern "C" size_t alp_compress(const double* in, size_t n, uint8_t* out) {
	static thread_local bufs b;
	uint8_t* p = out;
	for (size_t at = 0; at < n; at += RG) {
		size_t rows = std::min(RG, n - at);
		alp::state<double> st;
		alp::encoder<double>::init(in + at, 0, rows, b.smp, st);
		bool rd = st.scheme == alp::Scheme::ALP_RD;
		put(p, &rd);
		if (rd) {
			alp::rd_encoder<double>::init(in + at, 0, rows, b.smp, st);
			put(p, &st.right_bit_width); put(p, &st.left_bit_width);
			put(p, &st.actual_dictionary_size); put(p, st.left_parts_dict, st.actual_dictionary_size);
		}
		for (size_t v = 0; v < rows; v += V) {
			size_t m = std::min(V, rows - v);
			memcpy(b.val, in + at + v, m * 8);
			for (size_t i = m; i < V; i++) b.val[i] = b.val[m - 1];
			uint16_t c;
			if (rd) {
				alp::rd_encoder<double>::encode(b.val, b.rexc, b.pos, b.cnt, b.right, b.left, st);
				ffor::ffor(b.right, b.pright, st.right_bit_width, &st.right_for_base);
				ffor::ffor(b.left, b.pleft, st.left_bit_width, &st.left_for_base);
				c = b.cnt[0];
				put(p, &c);
				put(p, b.pright, V * st.right_bit_width / 64);
				put(p, b.pleft, V * st.left_bit_width / 16);
				put(p, b.rexc, c); put(p, b.pos, c);
			} else {
				alp::encoder<double>::encode(b.val, b.exc, b.pos, b.cnt, b.enc, st);
				alp::encoder<double>::analyze_ffor(b.enc, st.bit_width, b.base);
				ffor::ffor(b.enc, b.packed, st.bit_width, b.base);
				c = b.cnt[0];
				put(p, &c); put(p, &st.bit_width); put(p, &st.fac); put(p, &st.exp); put(p, b.base);
				put(p, b.packed, V * st.bit_width / 64);
				put(p, b.exc, c); put(p, b.pos, c);
			}
		}
	}
	return (size_t)(p - out);
}

extern "C" void alp_restore(const uint8_t* p, double* out, size_t n) {
	static thread_local bufs b;
	for (size_t at = 0; at < n; at += RG) {
		size_t rows = std::min(RG, n - at);
		alp::state<double> st;
		bool rd;
		get(p, &rd);
		if (rd) {
			get(p, &st.right_bit_width); get(p, &st.left_bit_width);
			get(p, &st.actual_dictionary_size); get(p, st.left_parts_dict, st.actual_dictionary_size);
		}
		for (size_t v = 0; v < rows; v += V) {
			size_t m = std::min(V, rows - v);
			uint16_t c;
			get(p, &c);
			if (rd) {
				get(p, b.pright, V * st.right_bit_width / 64);
				get(p, b.pleft, V * st.left_bit_width / 16);
				get(p, b.rexc, c); get(p, b.pos, c);
				unffor::unffor(b.pright, b.right, st.right_bit_width, &st.right_for_base);
				unffor::unffor(b.pleft, b.left, st.left_bit_width, &st.left_for_base);
				alp::rd_encoder<double>::decode(b.val, b.right, b.left, b.rexc, b.pos, &c, st);
			} else {
				get(p, &st.bit_width); get(p, &st.fac); get(p, &st.exp); get(p, b.base);
				get(p, b.packed, V * st.bit_width / 64);
				get(p, b.exc, c); get(p, b.pos, c);
				generated::falp::fallback::scalar::falp(b.packed, b.val, st.bit_width, b.base, st.fac, st.exp);
				alp::decoder<double>::patch_exceptions(b.val, b.exc, b.pos, &c);
			}
			memcpy(out + at + v, b.val, m * 8);
		}
	}
}
