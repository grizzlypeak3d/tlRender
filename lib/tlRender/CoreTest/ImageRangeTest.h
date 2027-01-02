// SPDX-License-Identifier: BSD-3-Clause
// Copyright Contributors to the tlRender project.

#pragma once

#include <ftk/TestLib/ITest.h>

namespace tl
{
    namespace core_tests
    {
        class ImageRangeTest : public ftk::test::ITest
        {
        protected:
            ImageRangeTest(const std::shared_ptr<ftk::Context>&);

        public:
            static std::shared_ptr<ImageRangeTest> create(const std::shared_ptr<ftk::Context>&);

            void run() override;

        private:
            void _types();
            void _notFinite();
            void _histogram();
            void _colorRange();
            void _large();
        };
    }
}
