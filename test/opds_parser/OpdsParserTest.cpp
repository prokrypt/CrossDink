#include <OpdsParser.h>
#include <XmlParserUtils.h>
#include <gtest/gtest.h>

#include <string>

namespace {

constexpr char kMultiAuthorFeed[] = R"(<?xml version="1.0" encoding="UTF-8"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <entry>
    <title>Book Title</title>
    <id>urn:booklore:book:90</id>
    <author><name>Main Author Name</name></author>
    <author><name>Translator Name</name></author>
    <link href="/api/v1/opds/90/download?fileId=691" rel="http://opds-spec.org/acquisition" type="application/epub+zip" title="EPUB"/>
  </entry>
</feed>)";

// Sanitized from a live Mayberry /opds/branches feed.
constexpr char kSummaryCountFeed[] = R"(<?xml version="1.0" encoding="UTF-8"?>
<feed xmlns="http://www.w3.org/2005/Atom" xmlns:opds="http://opds-spec.org/2010/catalog">
  <id>urn:example:branches</id>
  <title>Branches</title>
  <entry>
    <id>urn:example:branch:a</id>
    <title>Branch A</title>
    <summary type="text">12713 books</summary>
    <link rel="subsection" href="/opds/branch/a" type="application/atom+xml;profile=opds-catalog;kind=acquisition"></link>
  </entry>
  <entry>
    <id>urn:example:branch:b</id>
    <title>Branch B</title>
    <summary type="text">1 books</summary>
    <link rel="subsection" href="/opds/branch/b" type="application/atom+xml;profile=opds-catalog;kind=acquisition"></link>
  </entry>
  <entry>
    <id>urn:example:releases</id>
    <title>New Releases</title>
    <link rel="subsection" href="/opds/releases" type="application/atom+xml;profile=opds-catalog;kind=acquisition"></link>
  </entry>
  <entry>
    <id>urn:example:descr</id>
    <title>Described</title>
    <summary type="text">3 friends set out on a journey</summary>
    <link rel="subsection" href="/opds/descr" type="application/atom+xml;profile=opds-catalog;kind=navigation"></link>
  </entry>
</feed>)";

constexpr char kThrCountFeed[] = R"(<?xml version="1.0" encoding="UTF-8"?>
<feed xmlns="http://www.w3.org/2005/Atom" xmlns:thr="http://purl.org/syndication/thread/1.0">
  <entry>
    <title>Fiction</title>
    <summary>99 books</summary>
    <link rel="subsection" href="/fiction" type="application/atom+xml;profile=opds-catalog" thr:count="42"/>
  </entry>
  <entry>
    <title>A Book</title>
    <summary>5 stars</summary>
    <link href="/b.epub" rel="http://opds-spec.org/acquisition" type="application/epub+zip" length="1677721"/>
  </entry>
</feed>)";

}  // namespace

TEST(OpdsParserTest, MultipleAuthorsKeepFirstAuthor) {
  OpdsEntry entries[MAX_OPDS_FEED_ENTRIES];
  OpdsParser parser(entries);

  ASSERT_TRUE(parser.parse(kMultiAuthorFeed, sizeof(kMultiAuthorFeed) - 1));
  ASSERT_EQ(parser.getEntryCount(), 1u);
  ASSERT_NE(parser.getEntry(0), nullptr);
  EXPECT_EQ(parser.getEntry(0)->author, "Main Author Name");
}

TEST(OpdsParserTest, NavigationCountFromSummary) {
  OpdsEntry entries[MAX_OPDS_FEED_ENTRIES];
  OpdsParser parser(entries);

  ASSERT_TRUE(parser.parse(kSummaryCountFeed, sizeof(kSummaryCountFeed) - 1));
  ASSERT_EQ(parser.getEntryCount(), 4u);
  EXPECT_EQ(parser.getEntry(0)->count, 12713);
  EXPECT_EQ(parser.getEntry(1)->count, 1);
  EXPECT_EQ(parser.getEntry(2)->count, -1);
  EXPECT_EQ(parser.getEntry(3)->count, -1);
}

TEST(OpdsParserTest, NavigationCountFromIndentedSummary) {
  constexpr char feed[] = R"(<?xml version="1.0" encoding="UTF-8"?>
<feed xmlns="http://www.w3.org/2005/Atom">
  <entry>
    <id>urn:example:indented</id>
    <title>Indented</title>
    <summary type="text">
                        12713 books
                    </summary>
    <link rel="subsection" href="/opds/a" type="application/atom+xml;profile=opds-catalog;kind=acquisition"></link>
  </entry>
  <entry>
    <id>urn:example:sentence</id>
    <title>Sentence</title>
    <summary type="text">
        3 books      that were picked by the staff this week
    </summary>
    <link rel="subsection" href="/opds/b" type="application/atom+xml;profile=opds-catalog;kind=acquisition"></link>
  </entry>
</feed>)";
  OpdsEntry entries[MAX_OPDS_FEED_ENTRIES];
  OpdsParser parser(entries);

  ASSERT_TRUE(parser.parse(feed, sizeof(feed) - 1));
  ASSERT_EQ(parser.getEntryCount(), 2u);
  EXPECT_EQ(parser.getEntry(0)->count, 12713);
  EXPECT_EQ(parser.getEntry(1)->count, -1);
}

TEST(OpdsParserTest, ThrCountWinsAndBooksHaveNoCount) {
  OpdsEntry entries[MAX_OPDS_FEED_ENTRIES];
  OpdsParser parser(entries);

  ASSERT_TRUE(parser.parse(kThrCountFeed, sizeof(kThrCountFeed) - 1));
  ASSERT_EQ(parser.getEntryCount(), 2u);
  EXPECT_EQ(parser.getEntry(0)->type, OpdsEntryType::NAVIGATION);
  EXPECT_EQ(parser.getEntry(0)->count, 42);
  EXPECT_EQ(parser.getEntry(1)->type, OpdsEntryType::BOOK);
  EXPECT_EQ(parser.getEntry(1)->count, -1);
  EXPECT_EQ(parser.getEntry(0)->length, -1);
  EXPECT_EQ(parser.getEntry(1)->length, 1677721);
}

TEST(OpdsParserTest, OpenSearchDescriptionGivesSearchTemplate) {
  constexpr char kRoot[] = R"(<feed xmlns="http://www.w3.org/2005/Atom">
  <link rel="search" href="/opds/opensearch.xml" type="application/opensearchdescription+xml"/>
</feed>)";
  constexpr char kDescription[] = R"(<OpenSearchDescription xmlns="http://a9.com/-/spec/opensearch/1.1/">
  <Url type="text/html" template="/search?q={searchTerms}"/>
  <Url type="application/atom+xml;profile=opds-catalog" template="/opds/search?q={searchTerms}"/>
</OpenSearchDescription>)";
  OpdsEntry entries[MAX_OPDS_FEED_ENTRIES];
  OpdsParser parser(entries);

  ASSERT_TRUE(parser.parse(kRoot, sizeof(kRoot) - 1));
  EXPECT_EQ(parser.getSearchTemplate(), "");
  EXPECT_EQ(parser.getSearchDescriptionUrl(), "/opds/opensearch.xml");

  ASSERT_TRUE(parser.parse(kDescription, sizeof(kDescription) - 1));
  EXPECT_EQ(parser.getSearchTemplate(), "/opds/search?q={searchTerms}");
}

TEST(OpdsParserTest, EntrySearchLinkIsNotItsTarget) {
  constexpr char kFeed[] = R"(<feed xmlns="http://www.w3.org/2005/Atom">
  <link rel="search" type="application/atom+xml" href="/all?q={searchTerms}"/>
  <entry><title>Books</title>
    <link rel="subsection" type="application/atom+xml" href="/books"/>
    <link rel="search" type="application/atom+xml" href="/books/search?q={searchTerms}"/>
  </entry>
</feed>)";
  OpdsEntry entries[MAX_OPDS_FEED_ENTRIES];
  OpdsParser parser(entries);

  ASSERT_TRUE(parser.parse(kFeed, sizeof(kFeed) - 1));
  EXPECT_EQ(parser.getSearchTemplate(), "/all?q={searchTerms}");
  ASSERT_EQ(parser.getEntryCount(), 1u);
  EXPECT_EQ(parser.getEntry(0)->href, "/books");
}

TEST(OpdsParserTest, OpenSearchTotalAndLastPage) {
  constexpr char kMiddle[] =
      R"(<feed xmlns="http://www.w3.org/2005/Atom" xmlns:opensearch="http://a9.com/-/spec/opensearch/1.1/">
  <opensearch:totalResults> 120 </opensearch:totalResults>
  <opensearch:itemsPerPage>50</opensearch:itemsPerPage>
  <opensearch:startIndex>51</opensearch:startIndex>
  <link rel="next" href="/p3" type="application/atom+xml"/>
</feed>)";
  constexpr char kLast[] = R"(<feed xmlns="http://www.w3.org/2005/Atom" xmlns:os="http://a9.com/-/spec/opensearch/1.1/">
  <link rel="next" href="/p4" type="application/atom+xml"/>
  <os:totalResults>120</os:totalResults>
  <os:itemsPerPage>50</os:itemsPerPage>
  <os:startIndex>101</os:startIndex>
</feed>)";
  constexpr char kNoFields[] = R"(<feed xmlns="http://www.w3.org/2005/Atom">
  <link rel="next" href="/p2" type="application/atom+xml"/>
</feed>)";
  OpdsEntry entries[MAX_OPDS_FEED_ENTRIES];
  OpdsParser parser(entries);

  ASSERT_TRUE(parser.parse(kMiddle, sizeof(kMiddle) - 1));
  EXPECT_EQ(parser.getTotalResults(), 120);
  EXPECT_EQ(parser.getNextPageUrl(), "/p3");

  ASSERT_TRUE(parser.parse(kLast, sizeof(kLast) - 1));
  EXPECT_EQ(parser.getTotalResults(), 120);
  EXPECT_TRUE(parser.getNextPageUrl().empty());

  ASSERT_TRUE(parser.parse(kNoFields, sizeof(kNoFields) - 1));
  EXPECT_EQ(parser.getTotalResults(), -1);
  EXPECT_EQ(parser.getNextPageUrl(), "/p2");
}

TEST(OpdsParserTest, FeedCutAfterEntryLimitStillParses) {
  // The browser stops downloading once the limit is hit, so the cached bytes
  // end mid-document.
  const std::string feed(kSummaryCountFeed);
  const size_t cut = feed.find("Described");
  ASSERT_NE(cut, std::string::npos);
  OpdsEntry entries[2];
  OpdsParser parser(entries, 2);

  ASSERT_TRUE(parser.parse(feed.data(), cut));
  EXPECT_TRUE(parser.wasTruncated());
  EXPECT_EQ(parser.getEntryCount(), 2u);
}

TEST(OpdsParserTest, RejectsChunkImmediatelyOnXmlErrorAndCanRetry) {
  OpdsEntry entries[1];
  OpdsParser parser(entries);
  constexpr char invalid[] = "<feed><entry></feed>";
  EXPECT_EQ(parser.write(reinterpret_cast<const uint8_t*>(invalid), sizeof(invalid) - 1), 0u);
  EXPECT_EQ(parser.getErrorReason(), OpdsParserError::XML_PARSE);
  EXPECT_EQ(parser.write('x'), 0u);
  parser.flush();
  EXPECT_EQ(parser.getErrorReason(), OpdsParserError::XML_PARSE);
  ASSERT_TRUE(parser.parse(kMultiAuthorFeed, sizeof(kMultiAuthorFeed) - 1));
  EXPECT_EQ(parser.getEntryCount(), 1u);
}

TEST(OpdsParserTest, RejectsChunkImmediatelyOnBufferAllocationFailureAndCanRetry) {
  OpdsEntry entries[1];
  OpdsParser parser(entries);
  ASSERT_GT(XmlTestHeap::live, 0u);
  XmlTestHeap::limit = XmlTestHeap::live;
  EXPECT_EQ(parser.write('<'), 0u);
  EXPECT_EQ(parser.getErrorReason(), OpdsParserError::BUFFER_MEMORY);
  EXPECT_EQ(XmlTestHeap::live, 0u);
  EXPECT_EQ(parser.write('x'), 0u);
  parser.flush();
  EXPECT_EQ(parser.getErrorReason(), OpdsParserError::BUFFER_MEMORY);
  XmlTestHeap::limit = SIZE_MAX;
  ASSERT_TRUE(parser.parse(kMultiAuthorFeed, sizeof(kMultiAuthorFeed) - 1));
  EXPECT_EQ(parser.getEntryCount(), 1u);
}

TEST(OpdsParserTest, RejectsWritesWhenParserCannotBeAllocated) {
  OpdsEntry entries[1];
  XmlTestHeap::limit = 0;
  {
    OpdsParser parser(entries);
    EXPECT_EQ(parser.getErrorReason(), OpdsParserError::PARSER_MEMORY);
    EXPECT_EQ(parser.write('<'), 0u);
    EXPECT_EQ(XmlTestHeap::live, 0u);
  }
  XmlTestHeap::limit = SIZE_MAX;
}
