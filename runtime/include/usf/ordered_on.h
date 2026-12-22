/* Memory in x86 order, for the functions between this file and ordered_off.h (tools/lift/lift.py puts them there: those
 * with lock-prefixed instructions, xchg, pause, fences or a loop that waits for memory to change).
 *
 * x86 shows loads and stores to other cores in program order; ARM does not, and lock-free queues and spin locks of the
 * engine rely on it. A load here is followed by "load barrier" (dmb ishld), a store is preceded by a full one (dmb ish),
 * which gives x86's order; on x86 itself only the compiler is held back. The barriers also make the compiler read
 * memory again on each turn of a waiting loop. Not acquire/release instructions: those fault on unaligned addresses. */
#undef R8
#undef R16
#undef R32
#undef R64
#undef RF32
#undef RF64
#undef W8
#undef W16
#undef W32
#undef W64
#undef WF32
#undef WF64
#define USF_OLD(T, a) ({ T v_ = *(T *)HOST(a); __atomic_thread_fence(__ATOMIC_ACQUIRE); v_; })
#define USF_OST(T, a, v) ({ T s_ = (T)(v); __atomic_thread_fence(__ATOMIC_RELEASE); *(T *)HOST(a) = s_; })
#define R8(a) USF_OLD(uint8_t, a)
#define R16(a) USF_OLD(u16a, a)
#define R32(a) USF_OLD(u32a, a)
#define R64(a) USF_OLD(u64a, a)
#define RF32(a) USF_OLD(f32a, a)
#define RF64(a) USF_OLD(f64a, a)
#define W8(a, v) USF_OST(uint8_t, a, v)
#define W16(a, v) USF_OST(u16a, a, v)
#define W32(a, v) USF_OST(u32a, a, v)
#define W64(a, v) USF_OST(u64a, a, v)
#define WF32(a, v) USF_OST(f32a, a, v)
#define WF64(a, v) USF_OST(f64a, a, v)
