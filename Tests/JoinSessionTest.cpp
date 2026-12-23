#include <Scenario/Commands/Metadata/ChangeElementLabel.hpp>
#include <Scenario/Document/BaseScenario/BaseScenario.hpp>
#include <Scenario/Document/Interval/IntervalModel.hpp>
#include <Scenario/Document/ScenarioDocument/ScenarioDocumentModel.hpp>

#include <score/actions/Menu.hpp>
#include <score/actions/MenuManager.hpp>
#include <score/plugins/application/NetworkSessionInterface.hpp>

#include <core/command/CommandStack.hpp>
#include <core/document/DocumentModel.hpp>

#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>

#include <Network/Document/DocumentPlugin.hpp>

#include <score_test/App.hpp>
#include <score_test/Document.hpp>

#include <catch2/catch_test_macros.hpp>

namespace
{
// Runs a real event loop: processEvents() leaves the deleteLater() of a join pending.
template <typename Pred>
bool spin_until(Pred pred, int timeoutMs)
{
  QElapsedTimer t;
  t.start();
  while(!pred())
  {
    if(t.elapsed() > timeoutMs)
      return false;
    QEventLoop loop;
    QTimer::singleShot(20, &loop, &QEventLoop::quit);
    loop.exec();
  }
  return true;
}

// Answers the modal dialogs of a join: the address to join, then the warnings.
struct Joiner
{
  score::NetworkSessionInterface& net;
  int port{};
  QString address{"127.0.0.1"};
  QStringList warnings;
  QTimer poll;

  explicit Joiner(const score::GUIApplicationContext& ctx)
      : net{*score::findNetworkSessionInterface(ctx)}
  {
    QObject::connect(&poll, &QTimer::timeout, &poll, [this] {
      auto w = QApplication::activeModalWidget();
      if(auto box = qobject_cast<QMessageBox*>(w))
      {
        warnings << box->text();
        box->accept();
      }
      else if(auto spin = w ? w->findChild<QSpinBox*>() : nullptr)
      {
        w->findChild<QLineEdit*>()->setText(address);
        spin->setValue(port);
        w->findChild<QDialogButtonBox*>()->button(QDialogButtonBox::Ok)->click();
      }
    });
    poll.start(10);
  }

  void join(int p, std::vector<bool>& results)
  {
    port = p;
    net.joinSession(nullptr, [&results](bool ok) { results.push_back(ok); });
  }
};

// Accepts connections and never says anything.
struct SilentHost
{
  QTcpServer server;
  QList<QTcpSocket*> clients;

  SilentHost()
  {
    QObject::connect(&server, &QTcpServer::newConnection, &server, [this] {
      while(auto s = server.nextPendingConnection())
        clients << s;
    });
    REQUIRE(server.listen(QHostAddress::LocalHost));
  }

  bool dropped() const
  {
    return clients.size() == 1
           && clients[0]->state() == QAbstractSocket::UnconnectedState;
  }
};

// Stands between a joiner and a host. Small messages pass at once; a document
// takes about 20 s, or stops half-way.
struct SlowLink
{
  QTcpServer server;
  QTcpSocket toHost;
  QTcpSocket* client{};
  QByteArray pending;
  qsizetype chunk{}, stopAt{};
  bool stalls{}, stopped{};
  QTimer pace;

  SlowLink(int hostPort, bool stopHalfway)
      : stalls{stopHalfway}
  {
    QObject::connect(&server, &QTcpServer::newConnection, &server, [this, hostPort] {
      client = server.nextPendingConnection();
      QObject::connect(client, &QTcpSocket::readyRead, &toHost, [this] {
        toHost.write(client->readAll());
      });
      toHost.connectToHost(QHostAddress::LocalHost, hostPort);
    });
    QObject::connect(&toHost, &QTcpSocket::readyRead, &server, [this] {
      pending += toHost.readAll();
    });
    QObject::connect(&pace, &QTimer::timeout, &server, [this] {
      if(pending.isEmpty() || !client)
        return;
      if(!chunk && pending.size() > 3000)
      {
        chunk = pending.size() / 200 + 1;
        stopAt = pending.size() / 2;
      }
      // For good: the host goes on sending other messages
      stopped |= stalls && chunk && pending.size() < stopAt;
      if(stopped)
        return;
      const auto n = chunk ? chunk : pending.size();
      client->write(pending.left(n));
      pending.remove(0, n);
    });
    pace.start(100);
    REQUIRE(server.listen(QHostAddress::LocalHost));
  }
};

int closedPort()
{
  QTcpServer s;
  REQUIRE(s.listen(QHostAddress::LocalHost));
  return s.serverPort();
}

// The port "Make Server" is about to take: the first free one from 9090.
int nextHostPort()
{
  int port = 9090;
  for(QTcpServer s; !s.listen(QHostAddress::Any, port);)
    port++;
  return port;
}
}

TEST_CASE("A refused join reports its failure once")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    REQUIRE(score::findNetworkSessionInterface(ctx));
    Joiner j{ctx};
    std::vector<bool> results;
    j.join(closedPort(), results);
    REQUIRE(spin_until([&] { return !results.empty(); }, 5000));
    spin_until([] { return false; }, 500);
    CHECK(results == std::vector<bool>{false});
  });
}

TEST_CASE("An invalid address fails at once")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    REQUIRE(score::findNetworkSessionInterface(ctx));
    Joiner j{ctx};
    for(QString address : {"127.0.0.1:9090", "not an address"})
    {
      std::vector<bool> results;
      j.address = address;
      j.join(closedPort(), results);
      CHECK(spin_until([&] { return !results.empty(); }, 3000));
      spin_until([] { return false; }, 300);
      CHECK(results == std::vector<bool>{false});
    }
    CHECK(j.warnings.empty());
  });
}

TEST_CASE("The timeout of a join leaves the next one alone")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    REQUIRE(score::findNetworkSessionInterface(ctx));
    Joiner j{ctx};
    SilentHost first, second;
    std::vector<bool> refused, abandoned, last;

    j.join(closedPort(), refused);
    REQUIRE(spin_until([&] { return !refused.empty(); }, 5000));
    j.join(first.server.serverPort(), abandoned);
    REQUIRE(spin_until([&] { return first.clients.size() == 1; }, 5000));

    spin_until([] { return false; }, 4000);
    j.join(second.server.serverPort(), last);
    QElapsedTimer sinceLast;
    sinceLast.start();
    CHECK(abandoned == std::vector<bool>{false});
    CHECK(spin_until([&] { return first.dropped(); }, 2000));

    REQUIRE(spin_until([&] { return !last.empty(); }, 25000));
    CHECK(sinceLast.elapsed() > 14000);
    REQUIRE(j.warnings.size() == 1);
    CHECK(j.warnings[0].contains(QString::number(second.server.serverPort())));
    CHECK(spin_until([&] { return second.dropped(); }, 2000));

    spin_until([] { return false; }, 500);
    CHECK(refused == std::vector<bool>{false});
    CHECK(abandoned == std::vector<bool>{false});
    CHECK(last == std::vector<bool>{false});
  });
}

namespace
{
// Hosts a new document whose root interval is labelled "hosted"; returns its port.
int hostDocument(const score::GUIApplicationContext& ctx)
{
  auto host = score::test::new_document(ctx);
  REQUIRE(host);

  // Loading closes the current document when nothing was done in it.
  auto& root = safe_cast<Scenario::ScenarioDocumentModel&>(host->model().modelDelegate())
                   .baseScenario()
                   .interval();
  host->commandStack().redoAndPush(
      new Scenario::Command::ChangeElementLabel<Scenario::IntervalModel>{
          root, QStringLiteral("hosted")});

  const int port = nextHostPort();
  for(auto act : ctx.menus.get().at(score::Menus::File()).menu()->actions())
    if(act->text() == "Make Server")
      act->trigger();
  return port;
}

QString rootLabel(score::Document& doc)
{
  return safe_cast<Scenario::ScenarioDocumentModel&>(doc.model().modelDelegate())
      .baseScenario()
      .interval()
      .metadata()
      .getLabel();
}
}

TEST_CASE("Joining a session loads its document")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    REQUIRE(score::findNetworkSessionInterface(ctx));
    const int port = hostDocument(ctx);
    auto host = ctx.docManager.currentDocument();

    Joiner j{ctx};
    // Copied with a space around it
    j.address = " 127.0.0.1 ";
    std::vector<bool> results;
    j.join(port, results);
    REQUIRE(spin_until([&] { return !results.empty(); }, 10000));
    CHECK(results == std::vector<bool>{true});
    REQUIRE(ctx.docManager.documents().size() == 2);

    auto joined = ctx.docManager.currentDocument();
    REQUIRE(joined != host);
    CHECK(rootLabel(*joined) == "hosted");

    // The time limit of the attempt does not concern an open session.
    spin_until([] { return false; }, 16000);
    CHECK(results == std::vector<bool>{true});
    CHECK(j.warnings.empty());
    CHECK(ctx.docManager.documents().size() == 2);
  });
}

TEST_CASE("A slow transfer is not cut by the time limit")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    REQUIRE(score::findNetworkSessionInterface(ctx));
    SlowLink link{hostDocument(ctx), false};

    Joiner j{ctx};
    std::vector<bool> results;
    QElapsedTimer t;
    t.start();
    j.join(link.server.serverPort(), results);
    REQUIRE(spin_until([&] { return !results.empty(); }, 60000));
    CHECK(t.elapsed() > 16000);
    CHECK(results == std::vector<bool>{true});
    CHECK(j.warnings.empty());
    CHECK(rootLabel(*ctx.docManager.currentDocument()) == "hosted");
  });
}

TEST_CASE("A host that stops in the middle of the document is reported")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    REQUIRE(score::findNetworkSessionInterface(ctx));
    SlowLink link{hostDocument(ctx), true};

    Joiner j{ctx};
    std::vector<bool> results;
    j.join(link.server.serverPort(), results);
    REQUIRE(spin_until([&] { return !results.empty(); }, 60000));
    CHECK(results == std::vector<bool>{false});
    REQUIRE(j.warnings.size() == 1);
    CHECK(j.warnings[0].contains("stopped answering"));
  });
}

TEST_CASE("Make Server hosts only the current document")
{
  score::test::run_in_gui_app([](const score::GUIApplicationContext& ctx) {
    hostDocument(ctx);
    auto host = ctx.docManager.currentDocument();
    REQUIRE(host->context().findPlugin<Network::NetworkDocumentPlugin>());
    auto next = score::test::new_document(ctx);
    REQUIRE(next);
    REQUIRE(next != host);
    CHECK(!next->context().findPlugin<Network::NetworkDocumentPlugin>());
  });
}
