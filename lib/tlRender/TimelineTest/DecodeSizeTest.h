// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <ftk/TestLib/ITest.h>

namespace tl
{
    namespace timeline_tests
    {
        class DecodeSizeTest : public ftk::test::ITest
        {
        protected:
            DecodeSizeTest(const std::shared_ptr<ftk::Context>&);

        public:
            static std::shared_ptr<DecodeSizeTest> create(const std::shared_ptr<ftk::Context>&);

            void run() override;

        private:
            void _options();
            void _reduce();
            void _apply();
            void _timeline();
        };
    }
}
