#ifndef SRC_UTIL_FUNCTION_TRAITS_H_
#define SRC_UTIL_FUNCTION_TRAITS_H_

#include <functional>
#include <tuple>

namespace toolkit {

template <typename T>
struct function_traits;

// 普通函数
// Ordinary function
template <typename Ret, typename... Args>
struct function_traits<Ret(Args...)> {
public:
    static constexpr size_t arity = sizeof...(Args);
    using function_type = Ret(Args...);
    using return_type = Ret;
    using stl_function_type = std::function<function_type>;
    using pointer = Ret (*)(Args...);

    template <size_t I>
    struct args {
        static_assert(I < arity, "index is out of range, index must less than sizeof Args");
        using type = typename std::tuple_element<I, std::tuple<Args...>>::type;
    };
};

// 函数指针
// Function pointer
template <typename Ret, typename... Args>
struct function_traits<Ret (*)(Args...)> : function_traits<Ret(Args...)> {};

// std::function
template <typename Ret, typename... Args>
struct function_traits<std::function<Ret(Args...)>> : function_traits<Ret(Args...)> {};

// member function
// clang-format off
#define FUNCTION_TRAITS(...) \
    template <typename ReturnType, typename ClassType, typename... Args>\
    struct function_traits<ReturnType(ClassType::*)(Args...) __VA_ARGS__> : function_traits<ReturnType(Args...)>{};

// clang-format on

FUNCTION_TRAITS()
FUNCTION_TRAITS(const)
FUNCTION_TRAITS(volatile)
FUNCTION_TRAITS(const volatile)

// 函数对象
// Function object
template <typename Callable>
struct function_traits : function_traits<decltype(&Callable::operator())> {};

} /* namespace toolkit */

#endif /* SRC_UTIL_FUNCTION_TRAITS_H_ */
