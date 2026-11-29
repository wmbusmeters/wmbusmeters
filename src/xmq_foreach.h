/*
 Copyright (C) 2026 Fredrik Öhrström (gpl-3.0-or-later)

 This program is free software: you can redistribute it and/or modify
 it under the terms of the GNU General Public License as published by
 the Free Software Foundation, either version 3 of the License, or
 (at your option) any later version.

 This program is distributed in the hope that it will be useful,
 but WITHOUT ANY WARRANTY; without even the implied warranty of
 MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 GNU General Public License for more details.

 You should have received a copy of the GNU General Public License
 along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#ifndef XMQ_FOREACH_H
#define XMQ_FOREACH_H

#include"xmq.h"

#include<exception>

// xmqForeachRel is C code, a C++ exception must never unwind through it.
// This wrapper catches an exception thrown by the callback, stops the
// iteration, lets xmqForeachRel return normally (and free its xpath result)
// and then rethrows the exception to the caller. The callback is also typed,
// no cast to XMQNodeCallback is needed.

template<typename T> struct XmqForeachIdentity { typedef T type; };

template<typename T>
int xmq_foreach(XMQDoc *doc,
                const char *xpath,
                XMQProceed (*cb)(XMQDoc *doc, XMQNode *node, T *user_data),
                typename XmqForeachIdentity<T>::type *user_data,
                XMQNode *relative = NULL)
{
    struct Context
    {
        XMQProceed (*cb)(XMQDoc *doc, XMQNode *node, T *user_data);
        T *user_data;
        std::exception_ptr exception;
    };
    Context context { cb, user_data, nullptr };

    int n = xmqForeachRel(doc, xpath, [](XMQDoc *d, XMQNode *node, void *p) -> XMQProceed
    {
        Context *c = static_cast<Context*>(p);
        try
        {
            return c->cb(d, node, c->user_data);
        }
        catch (...)
        {
            c->exception = std::current_exception();
            return XMQ_STOP;
        }
    }, &context, relative);

    if (context.exception) std::rethrow_exception(context.exception);
    return n;
}

#endif
