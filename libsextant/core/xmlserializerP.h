/*
 * xmlserializerP.h -- a tree written back as XML (private; xmlserializer.c)
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#ifndef WINGS_XMLSERIALIZERP_H
#define WINGS_XMLSERIALIZERP_H

#include <stddef.h>

#include "domP.h"

/* node and what is under it as XML (DOM Parsing and Serialization, 3.2.1): a new string (SX_Free), its bytes in
 * *length (may be NULL) */
char *W_SerializeXML(const W_DomNode *node, size_t *length);

#endif
