/*
 * PROJECT:     PawOS Kit
 * LICENSE:     GPL-2.0-or-later (https://spdx.org/licenses/GPL-2.0-or-later)
 * PURPOSE:     Works out sums typed into the search box
 * COPYRIGHT:   Copyright 2026 Rune Paw
 */

#pragma once

#include <math.h>

/* + - * / ^ ( ) and % as in "20% * 80", with x, the times sign and the division sign understood too */
template<class C> class CSum
{
    const C *m_p;
    bool m_Bad;
    int m_Signs, m_Depth;

    void Skip() { while (*m_p == ' ') m_p++; }

    bool Take(int c)
    {
        Skip();
        if (*m_p != (C)c)
            return false;
        m_p++;
        return true;
    }

    double Number()
    {
        Skip();
        if (++m_Depth > 50)
            m_Bad = true;
        double v = 0;
        if (m_Bad)
            return 0;
        if (Take('('))
        {
            v = Sum();
            if (!Take(')') && *m_p)
                m_Bad = true;
        }
        else if (Take('-'))
        {
            v = -Power();
            m_Depth--;
            return v;
        }
        else
        {
            bool any = false;
            double part = 0.1;
            for (; (*m_p >= '0' && *m_p <= '9') || (*m_p == ',' && any); m_p++)
            {
                if (*m_p == ',')
                {
                    /* only between groups of three, as in 1,250 */
                    for (int i = 1; i <= 3; i++)
                    {
                        if (m_p[i] < '0' || m_p[i] > '9')
                        {
                            m_Bad = true;
                            return 0;
                        }
                    }
                    if (m_p[4] >= '0' && m_p[4] <= '9')
                        m_Bad = true;
                    continue;
                }
                v = v * 10 + (*m_p - '0');
                any = true;
            }
            if (*m_p == '.')
            {
                for (m_p++; *m_p >= '0' && *m_p <= '9'; m_p++, part /= 10)
                {
                    v += (*m_p - '0') * part;
                    any = true;
                }
            }
            if (!any)
                m_Bad = true;
        }
        while (Take('%'))
        {
            v /= 100;
            m_Signs++;
        }
        m_Depth--;
        return v;
    }

    double Power()
    {
        double v = Number();
        if (!m_Bad && Take('^'))
        {
            m_Signs++;
            v = pow(v, Power());
        }
        return v;
    }

    double Product()
    {
        double v = Power();
        while (!m_Bad)
        {
            if (Take('*') || Take('x') || Take('X') || Take(0xD7))
                v *= Power();
            else if (Take('/') || Take(0xF7))
                v /= Power();
            else
                break;
            m_Signs++;
        }
        return v;
    }

    double Sum()
    {
        double v = Product();
        while (!m_Bad)
        {
            if (Take('+'))
                v += Product();
            else if (Take('-'))
                v -= Product();
            else
                break;
            m_Signs++;
        }
        return v;
    }

public:
    /* False when it isn't a sum, so "2026" and "report 3" are still searched for */
    bool Work(const C *text, double &result)
    {
        m_p = text;
        m_Bad = false;
        m_Signs = m_Depth = 0;
        result = Sum();
        Take('=');
        Skip();
        return !m_Bad && !*m_p && m_Signs && result == result && result - result == 0;
    }
};
