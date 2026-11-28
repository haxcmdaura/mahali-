#pragma once

#include <optional>

#include <QVector>

#include "core/occasion_offer.h"
#include "database.h"

namespace app::data {

class OccasionOfferRepository {
public:
    explicit OccasionOfferRepository(Database& db);

    std::optional<core::OccasionOffer> findByOccasionAndProduct(int occasionId, int productId) const;
    QVector<core::OccasionOffer> findByOccasionId(int occasionId) const;
    QVector<core::OccasionOffer> findAll() const;
    int insert(const core::OccasionOffer& offer);
    // Phone-side new offer: staged under a negative id until the PC push maps it.
    int insertWithNegativeId(const core::OccasionOffer& offer);
    bool update(const core::OccasionOffer& offer);
    bool remove(int id);
    bool removeByOccasionId(int occasionId);

private:
    Database& m_db;
};

} // namespace app::data
