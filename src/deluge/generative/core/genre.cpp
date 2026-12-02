/*
 * Copyright © 2026 Lars Johansson
 *
 * This file is part of The Synthstrom Audible Deluge Firmware.
 *
 * The Synthstrom Audible Deluge Firmware is free software: you can redistribute it and/or modify it under the
 * terms of the GNU General Public License as published by the Free Software Foundation,
 * either version 3 of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY;
 * without even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along with this program.
 * If not, see <https://www.gnu.org/licenses/>.
 */

#include "generative/core/genre.h"
#include <cstring>

namespace deluge::generative {

namespace {
const Genre* const kGenres[] = {&genres::technoAcid,    &genres::technoMelodic, &genres::technoDub,
                                &genres::technoDetroit, &genres::ambient,       &genres::psytranceClassic,
                                &genres::psytranceGoa,  &genres::dub,           &genres::house};
static_assert(sizeof(kGenres) / sizeof(kGenres[0]) <= kMaxGenres);
} // namespace

std::span<const Genre* const> allGenres() {
	return kGenres;
}

const Genre* findGenre(const char* name) {
	for (const Genre* genre : kGenres) {
		if (std::strcmp(genre->name, name) == 0) {
			return genre;
		}
	}
	return nullptr;
}

const Genre& defaultGenre() {
	return genres::technoAcid;
}

} // namespace deluge::generative
