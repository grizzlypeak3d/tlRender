// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <ftk/TestLib/ITest.h>

namespace tl
{
    namespace timeline_tests
    {
        class ScopeTest : public ftk::test::ITest
        {
        protected:
            ScopeTest(const std::shared_ptr<ftk::Context>&);

        public:
            static std::shared_ptr<ScopeTest> create(const std::shared_ptr<ftk::Context>&);

            void run() override;

        private:
            void _enums();
            void _waveform();
            void _vectorscope();
            void _histogram();
            void _graticule();
            void _nits();
        };
    }
}
