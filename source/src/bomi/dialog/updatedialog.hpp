#ifndef UPDATEDIALOG_HPP
#define UPDATEDIALOG_HPP

// Checks GitHub for a new release and installs it. Only does something when the user opens it.
class UpdateDialog : public QDialog {
    Q_DECLARE_TR_FUNCTIONS(UpdateDialog)
public:
    // restart: starts the new version and quits this one; returns false if that is not possible
    UpdateDialog(const std::function<bool()> &restart, QWidget *parent = nullptr);
    ~UpdateDialog();
    auto check() -> void;
    static auto cleanUp() -> void; // deletes what an earlier update left behind
private:
    auto reject() -> void override;
    struct Data;
    Data *d;
};

#endif // UPDATEDIALOG_HPP
