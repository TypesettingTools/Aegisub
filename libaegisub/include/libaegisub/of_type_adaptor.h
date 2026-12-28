// Copyright (c) 2011, Thomas Goyne <plorkyeran@aegisub.org>
//
// Permission to use, copy, modify, and distribute this software for any
// purpose with or without fee is hereby granted, provided that the above
// copyright notice and this permission notice appear in all copies.
//
// THE SOFTWARE IS PROVIDED "AS IS" AND THE AUTHOR DISCLAIMS ALL WARRANTIES
// WITH REGARD TO THIS SOFTWARE INCLUDING ALL IMPLIED WARRANTIES OF
// MERCHANTABILITY AND FITNESS. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR
// ANY SPECIAL, DIRECT, INDIRECT, OR CONSEQUENTIAL DAMAGES OR ANY DAMAGES
// WHATSOEVER RESULTING FROM LOSS OF USE, DATA OR PROFITS, WHETHER IN AN
// ACTION OF CONTRACT, NEGLIGENCE OR OTHER TORTIOUS ACTION, ARISING OUT OF
// OR IN CONNECTION WITH THE USE OR PERFORMANCE OF THIS SOFTWARE.
//
// Aegisub Project http://www.aegisub.org/

#pragma once

#include <ranges>

namespace agi {
	namespace of_type_detail {

		/// Take the address of a value and dynamic_cast it to Type*
		template<class Type>
		struct cast_to {
			typedef Type *result_type;

			template<class InType> Type *operator()(InType &ptr) const {
				return typeid(ptr) == typeid(Type) ? static_cast<Type*>(&ptr) : nullptr;
			}

			template<class InType> Type *operator()(std::unique_ptr<InType>& ptr) const {
				return (*this)(*ptr);
			}

			template<class InType> Type *operator()(std::unique_ptr<InType> const& ptr) const {
				return (*this)(*ptr);
			}

			template<class InType> Type *operator()(InType *ptr) const {
				return (*this)(*ptr);
			}
		};

		template<class Type>
		inline bool not_null(Type *ptr) {
			return !!ptr;
		}
	}

	template<class T>
	constexpr auto of_type = std::views::transform(of_type_detail::cast_to<T>()) | std::views::filter(of_type_detail::not_null<T>);
}
