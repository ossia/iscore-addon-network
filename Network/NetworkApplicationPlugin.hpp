#pragma once
#include <score/plugins/application/GUIApplicationPlugin.hpp>
#include <score/plugins/application/NetworkSessionInterface.hpp>

#include <functional>
#include <memory>
#include <verdigris>

#ifdef OSSIA_DNSSD
class ZeroconfBrowser;
#endif

namespace Network
{
class ClientSession;
class ClientSessionBuilder;
class NetworkApplicationPlugin
    : public QObject
    , public score::GUIApplicationPlugin
    , public score::NetworkSessionInterface
{
  W_OBJECT(NetworkApplicationPlugin)

public:
  NetworkApplicationPlugin(const score::GUIApplicationContext& app);
  ~NetworkApplicationPlugin();

  void on_createdDocument(score::Document& doc) override;
  bool handleLoading() override;

  void joinSession(QWidget* parent, std::function<void(bool)> done) override;

  void
  setupClientConnection(QString name, QString ip, int port, QMap<QString, QByteArray>);
  W_SLOT(setupClientConnection)
  void
  setupPlayerConnection(QString name, QString ip, int port, QMap<QString, QByteArray>);
  W_SLOT(setupPlayerConnection)

private:
  void do_makeServer(score::Document& doc);
  GUIElements makeGUIElements() override;
  std::unique_ptr<ClientSessionBuilder> m_sessionBuilder;
  //! Reports the outcome of a join started through joinSession()
  std::function<void(bool)> m_onJoinDone;

  QString m_arg_net_join;
  QString m_arg_net_host;

#if defined(OSSIA_DNSSD)
  ZeroconfBrowser* m_serverBrowser{};
  ZeroconfBrowser* m_playerBrowser{};
#endif
};
}

using string_ba_map = QMap<QString, QByteArray>;
W_REGISTER_ARGTYPE(string_ba_map)
